#include "apps/shell/dock_session_impl.h"
#include <shellscalingapi.h>

namespace lume::shell {
using namespace platform::windows;
using namespace dock_session_internal;
namespace {
unsigned DockMonitorDpi(const RECT& bounds, HWND owner) {
    const auto monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    UINT x = 0, y = 0;
    if (monitor && SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) && x) return x;
    const auto fallback = GetDpiForWindow(owner);
    return fallback ? fallback : 96;
}

const char* MaterialStatus(WidgetMaterialState state) {
    switch (state) {
    case WidgetMaterialState::Ready: return "native-ready";
    case WidgetMaterialState::Starting: return "native-starting";
    case WidgetMaterialState::TransparentFallback: return "transparent-fallback";
    default: return "inactive";
    }
}
std::shared_ptr<const WidgetBitmap> ReadDockArtwork(const std::filesystem::path& file) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converted;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || width != 256 || height != 256 ||
        FAILED(factory->CreateFormatConverter(&converted)) ||
        FAILED(converted->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto bitmap = std::make_shared<WidgetBitmap>();
    bitmap->width = width;
    bitmap->height = height;
    bitmap->pixels.resize(static_cast<std::size_t>(width) * height);
    if (FAILED(converted->CopyPixels(nullptr, width * 4, width * height * 4,
                                     reinterpret_cast<BYTE*>(bitmap->pixels.data())))) return {};
    if (std::none_of(bitmap->pixels.begin(), bitmap->pixels.end(), [](auto pixel) { return pixel >> 24; })) return {};
    return bitmap;
}
bool SameItems(const std::vector<dock::Item>& a, const std::vector<dock::Item>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) {
        return x.kind == y.kind && x.path == y.path && x.name == y.name && x.running == y.running &&
               x.target == y.target && x.runningProgram == y.runningProgram &&
               x.orderIndex == y.orderIndex && x.previewPaths == y.previewPaths && x.window == y.window &&
               x.attention == y.attention && std::abs(x.progress - y.progress) < 0.005f &&
               x.progressState == y.progressState;
    });
}
}  // namespace

// Preferences: backup-protected atomic replacement, as the radial menu does.
void DockSession::Impl::Load() {
    if (options.preferencesPath.empty()) { load = "failed"; return; }
    std::string text;
    for (const auto& path : {options.preferencesPath, options.preferencesPath + ".bak"}) {
        if (!files.Exists(path)) continue;
        if (files.ReadBounded(path, dock::MaxPreferencesBytes, text) && dock::Decode(text, prefs, pathKey)) {
            load = path == options.preferencesPath ? "loaded" : "recovered";
            // t17 rejects unknown JSON keys. Keep its original control-center
            // field and inherit it until the two providers are selected separately.
            nativeSystemTray = prefs.nativeSystemPanel;
            std::string tray;
            const auto choice = options.preferencesPath + ".native-tray";
            if (files.Exists(choice) && files.ReadBounded(choice, 16, tray) &&
                (tray == "windows" || tray == "smooth")) nativeSystemTray = tray == "windows";
            bool dirty = false;
            if (prefs.summonMode == dock::SummonMode::Edge) {
                prefs.summonMode = dock::SummonMode::Shortcut;
                dirty = true;
            }
            for (std::size_t i = prefs.pinned.size(); i-- > 0;) {
                if (RecycleBinItem(prefs.pinned[i])) {
                    dock::Unpin(prefs, prefs.pinned[i], pathKey);
                    dirty = true;
                }
            }
            if (dirty) Save(prefs);
            return;
        }
        load = "failed";
    }
}
bool DockSession::Impl::SaveTrayChoice(bool native) {
    if (options.preferencesPath.empty()) return false;
    const auto path = options.preferencesPath + ".native-tray";
    const auto temporary = path + ".tmp";
    if (files.Write(temporary, native ? "windows" : "smooth") && files.Rename(temporary, path)) return true;
    files.Remove(temporary);
    return false;
}
bool DockSession::Impl::Save(const dock::Preferences& value) {
    const auto& path = options.preferencesPath;
    std::string text;
    if (path.empty() || !dock::Encode(value, text)) return false;
    std::string original;
    bool valid = false;
    if (files.Exists(path)) {
        dock::Preferences old;
        valid = files.ReadBounded(path, dock::MaxPreferencesBytes, original) && dock::Decode(original, old, pathKey);
        if (!valid) {
            bool isolated = false;
            for (unsigned i = 0; i < 1024; ++i) {
                const auto destination = path + ".corrupt" + (i ? "." + std::to_string(i) : "");
                if (!files.Exists(destination)) { isolated = files.Rename(path, destination); break; }
            }
            if (!isolated) return false;
        }
    }
    const auto temporary = path + ".tmp", backup = path + ".bak.tmp";
    const auto failed = [&] { files.Remove(temporary); files.Remove(backup); return false; };
    if (!files.Write(temporary, text)) return failed();
    if (valid && (!files.Write(backup, original) || !files.Rename(backup, path + ".bak"))) return failed();
    if (!files.Rename(temporary, path)) return failed();
    return true;
}
DockAppearance DockSession::Impl::Look(const dock::Preferences& value) {
    DockAppearance look;
    look.frosted = value.frosted;
    look.bounce = value.bounce;
    look.transparent = value.transparent;
    look.acrylic = value.acrylic;
    look.reflection = value.reflection;
    look.reflectionRatio = value.reflectionRatio;
    look.reflectionTransparency = value.reflectionTransparency;
    look.iconScale = value.iconScale;
    look.position = value.position;
    look.positionMode = value.positionMode;
    look.positionOffset = value.positionOffset;
    look.bottomOffset = value.bottomOffset;
    look.edge = value.edge;
    look.iconSpacing = value.iconSpacing;
    look.topmost = value.topmost;
    look.usageVisible = value.showStatusCapsule && value.showStatusUsage;
    look.usageStandalone = look.usageVisible;
    look.showTime = value.showClock;
    look.showDate = dock::StatusDate(value);
    look.showBatteryPercent = value.showStatusBatteryPercent;
    look.showImeBadge = value.showImeBadge;
    return look;
}
void DockSession::Impl::ResetLook(dock::Preferences& value) {
    value.frosted = value.transparent = value.acrylic = value.reflection = false;
    value.reflectionRatio = dock::DefaultReflectionRatio;
    value.reflectionTransparency = dock::DefaultReflectionTransparency;
    value.showRunning = true;
    value.showNotificationArea = true;
    value.nativeSystemPanel = false;
    value.embedTrayInControlCenter = true;
    value.showStatusNetwork = true;
    value.showStatusVolume = true;
    value.showStatusBattery = true;
    value.showImeIndicator = true;
    value.showClock = true;
    value.categoriesEnabled = false;
    value.showStatusCapsule = true;
    value.showStatusUsage = true;
    value.showStatusDate = true;
    value.showStatusBatteryPercent = true;
    value.showImeBadge = true;
    value.showTrayBadge = true;
    value.showClockBadge = true;
    value.minimizeToDock = true;
    value.showStartMenu = true;
    value.startMenuUsesLaunchpad = false;
    value.startMenuUsesSmooth = true;
    value.launchpadEnabled = true;
    value.edge = dock::Edge::Bottom;
    value.screen = -1;
    value.screenIdentity.clear();
    value.iconScale = dock::DefaultIconScale;
    value.position = dock::DefaultPosition;
    value.positionMode = dock::PositionCenter;
    value.positionOffset = dock::DefaultPositionOffset;
    value.bottomOffset = dock::DefaultBottomOffset;
    value.iconSpacing = dock::DefaultIconSpacing;
    value.launchpadScale=dock::DefaultLaunchpadScale;
    value.launchpadIconScale=dock::DefaultLaunchpadIconScale;
    value.bounce = 1;
    value.launchpadMaximized = false;
    value.launchpadTransparent = false;
    value.topmost = false;
    value.lumeVisible = true;
    value.lumePosition = 0;
}
bool DockSession::Impl::Running() const { return ready && ActiveDock().Visible(); }
std::optional<bool> DockSession::Impl::WindowAnimations(std::optional<bool> request) const {
    // This is Windows' own per-user preference. Never save a competing copy
    // in the Dock configuration or apply it during restore, reset or startup.
    if (options.verification && options.animationPreference) return options.animationPreference(request);
    ANIMATIONINFO info{sizeof(ANIMATIONINFO), 0};
    if (!SystemParametersInfoW(SPI_GETANIMATION, sizeof(info), &info, 0)) return {};
    if (!request || (info.iMinAnimate != 0) == *request) return info.iMinAnimate != 0;
    if (options.verification) return {};
    info.iMinAnimate = *request ? 1 : 0;
    if (!SystemParametersInfoW(SPI_SETANIMATION, sizeof(info), &info, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)) return {};
    if (!SystemParametersInfoW(SPI_GETANIMATION, sizeof(info), &info, 0)) return {};
    return info.iMinAnimate != 0;
}
std::wstring DockSession::Impl::State(bool applied, bool saved) const {
    std::size_t missingIcons=0;
    for(const auto& item:items)
        if(item.kind!=dock::Kind::Launchpad&&item.kind!=dock::Kind::Separator&&item.kind!=dock::Kind::Collection&&
           item.kind!=dock::Kind::SystemTray&&item.kind!=dock::Kind::StartMenu&&item.kind!=dock::Kind::NotificationArea&&
           item.kind!=dock::Kind::Network&&item.kind!=dock::Kind::Volume&&item.kind!=dock::Kind::Battery&&
           item.kind!=dock::Kind::ImeIndicator&&item.kind!=dock::Kind::Clock&&
           !icons.Find(OrganizerWide(item.kind==dock::Kind::Lume?lumePath:item.path)))++missingIcons;
    const auto& inventory = screens;
    int selected = prefs.screen < 0 ? Primary(inventory) : SelectedScreen(inventory);
    if (prefs.screen > 0 && !selected)
        selected = std::min(64, std::max(prefs.screen, static_cast<int>(inventory.size()) + 1));
    std::vector<std::string> names;
    for (const auto& screen : inventory) names.push_back(OrganizerUtf8(screen.friendlyName));
    auto categories = nlohmann::json::array();
    for (const auto& group : prefs.categories)
        categories.push_back({{"id",group.id},{"title",group.title},{"count",group.paths.size()}});
    auto snapshot = nlohmann::json{{"version", 1}, {"screen", selected}, {"screenNames", names},
        {"screenCount", inventory.size()}, {"type", "dock-state"}, {"enabled", prefs.enabled},
        {"running", Running()}, {"visibleItems", items.size()}, {"layersVisible", ActiveDock().LayersVisible()},
        {"missingIcons",missingIcons}, {"iconCachePaths",icons.CachedPaths()},
        {"material", prefs.transparent ? "none" : prefs.acrylic ? "acrylic" : prefs.frosted ? "frosted-glass" : "liquid-glass"},
        {"reflection", prefs.reflection}, {"showRunning", prefs.showRunning}, {"runningPreview", prefs.runningPreview},
        {"iconScale", prefs.iconScale},
        {"reflectionRatio", prefs.reflectionRatio}, {"reflectionTransparency", prefs.reflectionTransparency},
        {"systemTray", dock::SystemTrayAvailable && prefs.controlCenter},
        {"showNotificationArea", prefs.showNotificationArea},
        {"nativeSystemPanel", prefs.nativeSystemPanel},
        {"embedTrayInControlCenter", prefs.embedTrayInControlCenter},
        {"nativeSystemTray", nativeSystemTray},
        {"showStatusNetwork", prefs.showStatusNetwork},
        {"showStatusVolume", prefs.showStatusVolume},
        {"showStatusBattery", prefs.showStatusBattery},
        {"showImeIndicator", prefs.showImeIndicator},
        {"showClock", prefs.showClock},
        {"startMenuAction", prefs.startMenuUsesLaunchpad ? "launchpad" : SmoothStart() ? "smooth" : "windows"},
        {"topmost", prefs.topmost},
        {"summonEnabled",prefs.summonEnabled}, {"summonShortcutCode",prefs.summonShortcutCode},
        {"summonMode",dock::SummonModeName(prefs.summonMode)},
        {"summonHotkeyRegistered",summonHotkeyRegistered},
        {"bounce", prefs.bounce}, {"launchpadScale",prefs.launchpadScale},{"launchpadIconScale",prefs.launchpadIconScale},
        {"launchpadMaximized",prefs.launchpadMaximized},{"launchpadTheme",prefs.launchpadTransparent?"transparent":"dark"},{"launchpadRemoved",prefs.removed.size()},
        {"position", prefs.position},
        {"positionMode",prefs.positionMode==dock::PositionLeft?"left":prefs.positionMode==dock::PositionRight?"right":"center"},
        {"positionOffset",prefs.positionOffset}, {"bottomOffset", prefs.bottomOffset}, {"iconSpacing", prefs.iconSpacing},
        {"edge", dock::EdgeName(prefs.edge)}, {"showStartMenu", prefs.showStartMenu}, {"launchpadEnabled", prefs.launchpadEnabled},
        {"categoriesEnabled",prefs.categoriesEnabled}, {"categories",std::move(categories)},
        {"minimizeToDock",prefs.minimizeToDock},
        {"showStatusCapsule",prefs.showStatusCapsule},
        {"showStatusUsage",prefs.showStatusUsage},
        {"showStatusDate",dock::StatusDate(prefs)},
        {"showStatusBatteryPercent",prefs.showStatusBatteryPercent},
        {"showImeBadge",prefs.showImeBadge},
        {"showTrayBadge",prefs.showTrayBadge},
        {"showClockBadge",prefs.showClockBadge},
        {"pinned", prefs.pinned.size()}, {"added", prefs.added.size()},
        {"materialStatus", MaterialStatus(ActiveDock().MaterialState())}, {"loadStatus", load}, {"error", error},
        {"result", applied ? "applied" : "snapshot"}, {"saved", saved}};
    if (const auto enabled = WindowAnimations()) snapshot["minimizeAnimation"] = *enabled;
    return OrganizerWide(snapshot.dump());
}
std::shared_ptr<const WidgetBitmap> DockSession::Impl::DockArtwork(Artwork id) {
    static constexpr std::array names{L"launchpad.png", L"control-center.png", L"system-tray.png"};
    const auto index = static_cast<std::size_t>(id);
    auto& cached = artwork[index];
    if (!cached.attempted && !artworkDirectory.empty()) {
        cached.attempted = true;
        cached.bitmap = ReadDockArtwork(artworkDirectory / names[index]);
    }
    return cached.bitmap;
}
std::shared_ptr<const WidgetBitmap> DockSession::Impl::Icon(const dock::Item& item) {
    switch (item.kind) {
    case dock::Kind::Launchpad: return DockArtwork(Artwork::Launchpad);
    case dock::Kind::SystemTray: return DockArtwork(Artwork::ControlCenter);
    case dock::Kind::NotificationArea: return DockArtwork(Artwork::SystemTray);
    default: break;
    }
    const auto& path = item.kind == dock::Kind::Lume ? lumePath : item.path;
    return path.empty() ? nullptr : icons.Find(OrganizerWide(path));
}
void DockSession::Impl::UpdateIcons() {
    if (!helper) return;
    std::vector<std::wstring> paths;
    for (const auto& item : items) {
        if (item.kind == dock::Kind::Collection) {
            for (const auto& member : item.previewPaths) paths.push_back(OrganizerWide(member));
        } else {
            const auto& path = item.kind == dock::Kind::Lume ? lumePath : item.path;
            if (!path.empty()) paths.push_back(OrganizerWide(path));
        }
    }
    if (!lumePath.empty()) paths.push_back(OrganizerWide(lumePath));
    const auto append = [&](const std::vector<dock::Entry>& page) {
        for (const auto& entry : page) {
            if (entry.collection) {
                for (const auto& path : entry.previewPaths) paths.push_back(OrganizerWide(path));
            } else if (!entry.path.empty() && entry.kind != dock::EntryKind::Command)
                paths.push_back(OrganizerWide(entry.path));
        }
    };
    if (launchpad.Visible()) append(launchpad.PageEntries());
    if (collectionPopup.Visible()) append(collectionPopup.PageEntries());
    const auto visibleEnd = paths.size();
    // Prefetch only the next page, or the saved first page before first
    // open. These paths never displace a visible organizer tile.
    if (!gameIdle && prefs.launchpadEnabled) {
        if (launchpad.Visible()) append(launchpad.PageEntries(1));
        else if (launchpadDesktopValid || !prefs.added.empty() || !prefs.collections.empty()) {
            if (!firstPage) {
                // User-added items are already known before the first
                // desktop enumeration. Re-rank once the result arrives.
                const std::vector<std::string> pending;
                firstPage = dock::PageItems(dock::LaunchpadItems(launchpadDesktopValid ? launchpadDesktop : pending, prefs.added, prefs.order,
                    pathKey, searchKey, prefs.collections, prefs.removed), 0);
            }
            append(*firstPage);
        }
        if (collectionPopup.Visible()) append(collectionPopup.PageEntries(1));
    }
    unsigned dpi = 96;
    for (std::size_t slot = 0; slot < projected.size(); ++slot)
        dpi = std::max(dpi, DockMonitorDpi(projected[slot].bounds, docks[slot]->Handle()));
    // Cap decoded icons at 128px (matches SharedOrganizerIconCache 4x smaller footprint).
    iconPixels = std::min(128u, static_cast<unsigned>(std::ceil(DockWindow::IconSize * DockWindow::MaxScale * dpi / 96 * prefs.iconScale / 100)));
    iconPixels = std::max(iconPixels, std::min(128u, static_cast<unsigned>(std::ceil(52.f * dpi / 96 * prefs.launchpadIconScale / 100))));
    // Keep the Dock's own icons first when the launchpad pushes the unique
    // path count past the cache bound. The cache validates before mutating,
    // so a rejected update still retains the previous visible icons.
    std::set<std::wstring> seen;
    std::vector<std::wstring> unique;
    std::vector<std::wstring> candidates;
    unique.reserve(std::min(paths.size(), MaxIconPaths));
    std::size_t visibleCount = 0;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        auto& path = paths[i];
        if (!seen.insert(path).second) continue;
        if (unique.size() >= MaxIconPaths) break;
        if (i < visibleEnd) ++visibleCount;
        // Same inputs as organizer_icon_host::IsRecycleBinShortcut, including
        // collection previews, folder flyouts and prefetched Launchpad pages.
        if (telemetryState && (_wcsicmp(path.c_str(), RecycleBinLocation) == 0 ||
            DockTelemetryDemand::IsShortcut(path)))
            candidates.push_back(path);
        unique.push_back(std::move(path));
    }
    const HWND target = helper;
    if (!icons.SetViewport(target, unique, visibleCount, [target, pending = iconNotificationPending, alive = iconCallbackAlive] {
            if (!alive->load()) return;
            if (!pending->exchange(true) && !PostMessageW(target, IconsUpdated, 0, 0)) pending->store(false);
        }, iconPixels)) {
        OutputDebugStringW(L"Lume Dock icon cache update rejected\n");
        return; // The previous viewport remains active.
    }
    if (telemetryState) {
        std::lock_guard lock(telemetryState->mutex);
        if (telemetryState->demand.SelectIcons(std::move(candidates), std::exchange(reloadIconLinks, false))) {
            if (telemetryState->demand.Pending()) telemetryState->cv.notify_one();
        }
    }
}
void DockSession::Impl::ResolveTargets() {
    firstPage.reset();
    pendingLaunch = {};
    targets.clear();
    startDockPins.clear();
    for (const auto& path : prefs.pinned) {
        targets.push_back(dock_sources::ShortcutTarget(path));
        // Reuse the normalized identities across projections and searches.
        startDockPins.emplace(pathKey(path), path);
        if (targets.back().rfind("shell:AppsFolder\\", 0) == 0)
            startDockPins.emplace(pathKey(targets.back()), path);
    }
}
// Virtual AppsFolder items are pinned via the same PIDL shortcuts as
// dragged Shell items. Resolve the saved path by identity, never by title.
std::optional<std::string> DockSession::Impl::StartDockPin(const std::wstring& path) const {
    if (stopped || !ready || path.empty()) return {};
    const auto key = pathKey(OrganizerUtf8(path));
    if (key.empty()) return {};
    const auto found = startDockPins.find(key);
    if (found != startDockPins.end()) return found->second;
    return {};
}
std::size_t DockSession::Impl::ResolveDockItem(std::size_t index) const {
    const auto displayed = ActiveDock().ItemAt(index);
    if (!displayed) return DockWindow::None;
    const auto key = dock::MotionKey(*displayed);
    for (std::size_t i = 0; i < items.size(); ++i)
        if (dock::MotionKey(items[i]) == key) return i;
    return DockWindow::None;
}
bool DockSession::Impl::Refresh(bool force) {
    if (!ready) return false;
    if (!summoned) {
        for (std::size_t slot = 0; slot < projected.size() && slot < docks.size(); ++slot) {
            if (docks[slot]->IsTemporarilySummoned() && !docks[slot]->IsAutoHidden()) {
                docks[slot]->RestoreDesktopLayer();
            }
        }
    }
    if (gameIdle && !force && !summoned) return true;
    bool inventoryChanged = false;
    const auto now = GetTickCount64();
    const bool displayInvalidated = !checkedScreens;
    if (force || displayInvalidated || now - checkedScreens >= 1000) {
        checkedScreens = now;
        auto inventory = ReadScreens();
        if (!inventory.empty() && inventory != screens) {
            inventoryChanged = true;
            screens = std::move(inventory);
            BindLegacyScreen();
        }
    }
    auto desired = Targets();
    if (desired.empty()) { diag::Log("dock", "restore: no display available"); return false; }
    const bool moved = desired != projected;
    // A forced layout is not a request for synchronous window enumeration.
    // Startup, verification and a suspended/unavailable worker still need a live fallback.
    const bool fromWorker = cachedRunningApps && telemetryState && !gameIdle && !options.verification;
    auto running = fromWorker ? *cachedRunningApps : dock_sources::RunningApps();
    running.erase(std::remove_if(running.begin(), running.end(), [](const dock::RunningApp& app) {
        return dock_sources::IsRecycleBin(app.executable);
    }), running.end());
    // The right side represents open apps independently of pinned shortcuts
    // and collections on the left.
    const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
    const bool managerOpen = managerVisible && managerVisible();
    if (managerOpen && managerHwnd && IsWindow(managerHwnd) && !lumePath.empty()) {
        const auto handle = reinterpret_cast<std::uint64_t>(managerHwnd);
        running.push_back({lumePath, "HaloDesk", false, handle});
    }
    auto effectivePrefs = prefs;
    if (effectivePrefs.showStatusCapsule && effectivePrefs.showStatusBattery && !options.verification) {
        if (!batteryCheckedAt) {
            // Fast Win32 GetSystemPowerStatus (<0.05ms) for initial laptop/desktop detection.
            liveBattery = dock_sources::ReadLiveBattery();
            batteryCheckedAt = now;
        }
        if (!liveBattery.available) effectivePrefs.showStatusBattery = false;
    }
    if (nativeSystemTray) effectivePrefs.embedTrayInControlCenter = false;
    auto next = dock::DockItemsFor(effectivePrefs, targets, running, pathKey, lumePath, managerOpen);
    // The native minimize query is synchronous. Reuse the snapshot that
    // produced the icons, including before the worker's first publication.
    if (!gameIdle && prefs.minimizeToDock)
        minimizeApps = fromWorker ? cachedRunningApps :
            std::make_shared<const std::vector<dock::RunningApp>>(std::move(running));
    else minimizeApps.reset();
    if (moved) minimizeClick = {};
    PruneAttention();
    auto coveredBySet = [&](const std::set<std::string>& keys, const std::set<std::string>& sources,
                            const std::string& key, const dock::Item* candidate) -> bool {
        if (!key.empty() && keys.count(key)) return true;
        if (!key.empty()) {
            const auto stem = StemLower(key);
            for (const auto& src : sources) {
                if (MatchesAttentionSourceName(stem, src)) return true;
            }
        }
        if (candidate) {
            for (const auto& src : sources) {
                if (ItemMatchesAttentionSource(*candidate, src)) return true;
            }
        }
        return false;
    };
    std::set<std::string> dockOwnedKeys, dockOwnedSources;

    // Pass 1 (Dock Main Area Priority): deduplicate across Pinned/Running/Window
    // so each alerting app displays at most 1 crisp top-right red dot.
    unsigned trayDemand = 0;
    for (auto& item : next) {
        if (item.kind == dock::Kind::Lume) item.running = managerOpen;
        if (item.kind == dock::Kind::Pinned && !options.verification) {
            // Even a pin with an open window can receive a middle-click.
            const bool wechat = ItemMatchesAttentionSource(item, "wechat");
            const bool qq = ItemMatchesAttentionSource(item, "qq");
            trayDemand |= DockTrayDemand(nativeSystemTray, static_cast<bool>(options.openTrayApp), wechat, qq);
            // The native Windows tray has no Smooth registration feed.
            if (!item.running && nativeSystemTray && liveTrayPresenceReady) {
                item.running = (liveTrayPresence.wechat && wechat) || (liveTrayPresence.qq && qq);
            } else if (!item.running) {
                const auto key = pathKey(item.target.empty() ? item.path : item.target);
                item.running = trayPrograms.count(key) != 0 || std::any_of(trayPrograms.begin(), trayPrograms.end(),
                    [&](const auto& program) { return dock::InstallSubfolder(key, program); });
            }
        }
        if (item.kind == dock::Kind::Window && attentionWindows.count(item.window)) {
            const auto key = pathKey(item.path);
            if (!coveredBySet(dockOwnedKeys, dockOwnedSources, key, &item)) {
                item.attention = true;
                if (!key.empty()) dockOwnedKeys.insert(key);
            }
        } else if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) {
            const auto primaryKey = pathKey(!item.runningProgram.empty() ? item.runningProgram :
                                            !item.target.empty() ? item.target : item.path);
            const auto altKey = item.kind == dock::Kind::Pinned && !item.path.empty() ? pathKey(item.path) : std::string{};
            if (coveredBySet(dockOwnedKeys, dockOwnedSources, primaryKey, &item) ||
                (!altKey.empty() && coveredBySet(dockOwnedKeys, dockOwnedSources, altKey, &item))) {
                continue;
            }
            bool matched = false;
            if (!primaryKey.empty() && attentionApps.count(primaryKey)) matched = true;
            else if (!altKey.empty() && attentionApps.count(altKey)) matched = true;
            for (const auto& [source, _] : attentionSources) {
                if (ItemMatchesAttentionSource(item, source)) {
                    matched = true;
                    dockOwnedSources.insert(source);
                }
            }
            if (matched) {
                item.attention = true;
                if (!primaryKey.empty()) dockOwnedKeys.insert(primaryKey);
                if (!altKey.empty()) dockOwnedKeys.insert(altKey);
            }
        }
    }

    if (telemetryState) {
        std::lock_guard lock(telemetryState->mutex);
        if (telemetryState->demand.SelectTray(trayDemand)) {
            liveTrayPresenceReady = false;
            if (trayDemand) telemetryState->cv.notify_one();
        }
    }

    // Explorer can hide one of the two layered Dock windows while
    // restarting its desktop host. Keep refreshing in that state so the
    // Dock re-shows and restacks instead of waiting for a process restart.
    const bool taskbarHiddenNow = options.taskbarFullyHidden && options.taskbarFullyHidden();
    if (!force && !moved && SameItems(next, items) && std::all_of(docks.begin(), docks.begin() + projected.size(),
            [](const auto& window) { return window->LayersVisible(); })) {
        // DisplayMonitor equality does not include DPI.
        if (displayInvalidated) UpdateIcons();
        if (taskbarHiddenNow != lastSyncedTaskbarHidden) SyncMouseHookState();
        if (inventoryChanged && notify) notify(State(), false);
        return true;
    }
    items = std::move(next);
    bool keepSummon = false;
    bool keepPendingEdge = false;
    if (moved) {
        // A taskbar reservation moves the work area within an unchanged
        // monitor. Reflow the Dock without ending an active summon or
        // cancelling/latching an edge trigger, even if another display
        // changes during the transition.
        const auto sameExceptWork = [](DisplayMonitor nextMonitor, const DisplayMonitor& before) {
            nextMonitor.work = before.work;
            return nextMonitor == before;
        };
        const bool workOnly = std::equal(desired.begin(), desired.end(), projected.begin(), projected.end(),
            sameExceptWork);
        keepSummon = workOnly || (summoned && summonedSlot < projected.size() &&
            summonedSlot < desired.size() && sameExceptWork(desired[summonedSlot], projected[summonedSlot]));
        keepPendingEdge = pendingEdgeSummon && *pendingEdgeSummon < projected.size() &&
            *pendingEdgeSummon < desired.size() &&
            sameExceptWork(desired[*pendingEdgeSummon], projected[*pendingEdgeSummon]);
        if (!keepSummon) {
            if (summoned) EndSummon();
            else if (!keepPendingEdge) CancelEdgeSummon();
            activeSlot = 0;
        } else if (activeSlot >= desired.size()) {
            activeSlot = summoned ? summonedSlot : 0;
        }
        quickPanel.Hide(); collectionPopup.Hide(); launchpad.Hide();
    }
    while (docks.size() < desired.size()) docks.push_back(std::make_unique<DockWindow>(instance, Ports(docks.size())));
    for (std::size_t slot = desired.size(); slot < projected.size(); ++slot) docks[slot]->Stop();
    projected = std::move(desired);
    auto look = Look(prefs);
    for (std::size_t slot = 0; slot < projected.size(); ++slot) {
        look.monitor = projected[slot];
        if (!docks[slot]->Show(items, look)) {
            diag::Log("dock", "window show or paint failed, slot=" + std::to_string(slot));
            error = "runtime"; return false;
        }
    }
    if (moved && !keepSummon && !keepPendingEdge) ResetSummonEdge();
    UpdateIcons();
    UpdateTrayStatus();
    SyncMouseHookState();
    if (inventoryChanged && !applying && notify) notify(State(), false);
    return true;
}

RECT DockSession::Impl::LaunchpadAnchorBounds() const {
    const RECT dockRect = ActiveDock().ScreenBounds();
    for (std::size_t n = 0; n < items.size(); ++n) {
        if (items[n].kind == dock::Kind::Launchpad) {
            const RECT icon = ActiveDock().IconBounds(n);
            if (icon.right > icon.left && icon.bottom > icon.top) {
                if (dock::Vertical(prefs.edge)) {
                    return {dockRect.left, icon.top, dockRect.right, icon.bottom};
                }
                return {icon.left, dockRect.top, icon.right, dockRect.bottom};
            }
            break;
        }
    }
    return dockRect;
}
bool DockSession::Impl::LaunchpadHotkeyBlocked() const {
    namespace wl = platform::windows::window_layer;
    if (gameIdle || gameWindow || wl::balancedIdle) return true;
    const RECT dockArea = ActiveDock().ScreenBounds();
    const auto ctx = wl::ReadContext();
    if (ctx.exclusive || ctx.allDisplays) return true;
    if (!IsRectEmpty(&dockArea)) {
        if (wl::Protected(dockArea, ctx, true)) return true;
        if (wl::MaximizedOn(dockArea, ctx)) return true;
    }
    return false;
}
void DockSession::Impl::TriggerLaunchpad() {
    if (stopped || !ready || !prefs.enabled || !prefs.launchpadEnabled) return;
    if (!launchpad.Visible() && LaunchpadHotkeyBlocked()) return;
    ToggleLaunchpad();
}
void DockSession::Impl::SetDoNotDisturbCallback(std::function<void(bool)> onToggle, bool initialState) {
    onDoNotDisturbToggle = std::move(onToggle);
    doNotDisturb = initialState;
    UpdateTrayStatus();
}
void DockSession::Impl::SetLaunchpadHotkey(const std::string& hotkey) {
    launchpadHotkeyStr = hotkey;
    UpdateLaunchpadHotkey();
}
bool DockSession::Impl::ToggleLaunchpad() {
    if (!prefs.launchpadEnabled || !ActiveDock().Visible()) return false;
    quickPanel.Hide();
    collectionPopup.Hide();
    if (launchpad.Visible()) { launchpad.Hide(); return true; }
    // Also cover upgrades with an enabled but uninitialised category bar
    // and a desktop that was empty when categories were first enabled.
    if (prefs.categoriesEnabled && !prefs.categoriesInitialized && prefs.categories.empty()) {
        auto next = prefs;
        const auto change = SeedCategories(next);
        if (change == dock::Change::Changed) Changed(SaveCategories(std::move(next), change));
    }
    SyncTelemetryOptions(true);
    if (launchpad.Show(LaunchpadAnchorBounds(), prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic, interactionDock)) return true;
    error = "launchpad"; Changed(false);
    return false;
}
void DockSession::Impl::OpenWindowsStart(bool quickLinks) {
    if (options.verification && !options.sendStartInput) return;
    launchpad.Hide();
    quickPanel.Hide();
    EndSummon();
    if (GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0 ||
        GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_MENU) < 0 ||
        GetAsyncKeyState(VK_SHIFT) < 0 || (quickLinks && GetAsyncKeyState('X') < 0)) return;
    if (!quickLinks && !options.verification && options.suppressTaskbarForStartMenu) {
        options.suppressTaskbarForStartMenu();
    }
    // Explorer owns both Start (Win) and the Start button context menu (Win+X).
    INPUT input[4]{};
    const UINT count = quickLinks ? 4u : 2u;
    for (UINT i = 0; i < count; ++i) {
        const bool win = i == 0 || i == count - 1;
        input[i].type = INPUT_KEYBOARD;
        input[i].ki.wVk = win ? VK_LWIN : 'X';
        input[i].ki.dwFlags = (win ? KEYEVENTF_EXTENDEDKEY : 0) | (i >= count / 2 ? KEYEVENTF_KEYUP : 0);
    }
    const auto send = [&](UINT n, INPUT* keys) {
        return options.sendStartInput ? options.sendStartInput(n, keys, sizeof(INPUT)) : SendInput(n, keys, sizeof(INPUT));
    };
    const UINT sent = send(count, input);
    if (sent && sent < count) {
        // A short write must only release keys that this request pressed.
        const UINT releases = quickLinks && sent == 2 ? 2u : 1u;
        send(releases, input + count - releases);
    }
}
void DockSession::Impl::OpenNotificationArea(std::size_t index) {
    if (!options.verification) { OpenPanel(true, index); return; }
    if (!options.openNotificationAreaForTest) return;
    const auto icon = index == DockWindow::None ? ActiveDock().StatusBounds() : ActiveDock().IconBounds(index);
    if (IsRectEmpty(&icon)) return;
    const auto bounds = ActiveDock().ScreenBounds();
    const int gap = MulDiv(6, DockMonitorDpi(icon, ActiveDock().Handle()), 96);
    POINT anchor{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
    switch (prefs.edge) {
    case dock::Edge::Bottom: anchor.y = bounds.top - gap; break;
    case dock::Edge::Top: anchor.y = bounds.bottom + gap; break;
    case dock::Edge::Left: anchor.x = bounds.right + gap; break;
    case dock::Edge::Right: anchor.x = bounds.left - gap; break;
    }
    options.openNotificationAreaForTest(anchor);
}
void DockSession::Impl::ActivateManager(bool openIfClosed, HWND foreground) {
    const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
    const bool managerOpen = managerVisible && managerVisible();
    if (managerOpen && managerHwnd && IsWindow(managerHwnd)) {
        const bool inFront = dock_sources::OwnsDockForeground(managerHwnd, foreground) ||
            ((options.verification || !foreground) && dock_sources::OwnsDockForeground(managerHwnd, GetActiveWindow()));
        if (inFront) {
            PostMessageW(managerHwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            return;
        }
        if (options.presentManager) {
            options.presentManager();
            return;
        }
        if (dock_sources::FocusWindow(reinterpret_cast<std::uint64_t>(managerHwnd))) return;
    }
    if ((openIfClosed || !options.managerWindow) && openManager) openManager();
}
void DockSession::Impl::OpenImeMenu(std::size_t index, POINT fallbackPoint) {
    if (stopped || !ready || options.verification) return;
    const auto methods = dock_sources::ListInputMethods(lastExternalForeground);
    const RECT iconRect = ActiveDock().IconBounds(index);
    const RECT dockRect = ActiveDock().ScreenBounds();
    POINT anchor = fallbackPoint;
    if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
        anchor.x = (iconRect.left + iconRect.right) / 2;
        anchor.y = prefs.edge == dock::Edge::Bottom
            ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
            : iconRect.top;
    }
    std::vector<LumeWidgetMenu::Action> actions;
    if (!trayStatus.imeBadge.empty()) {
        actions.push_back({trayStatus.inputChinese ? L"切换为英文输入 (英)" : L"切换为中文输入 (中)", 1});
    }
    actions.push_back({trayStatus.capsLock ? L"关闭大写锁定 (A → a)" : L"开启大写锁定 (a → A)", 4});
    actions.push_back({L"", 0});
    constexpr UINT kMethodBase = 100;
    for (std::size_t idx = 0; idx < methods.size() && idx < 20; ++idx) {
        actions.push_back({(methods[idx].active ? L"✓  " : L"    ") + methods[idx].label,
                           kMethodBase + static_cast<UINT>(idx)});
    }
    if (!methods.empty()) actions.push_back({L"", 0});
    actions.push_back({L"切换键盘布局 (Win+Space)", 2});
    actions.push_back({L"输入法与语言设置", 3});
    UINT command = 0;
    {
        MenuHoverGuard guard(this);
        command = Menu([&] {
            return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, actions, true,
                                             LumeWidgetMenu::Scope::Application, true);
        });
    }
    if (stopped || !ready || !command) return;
    if (command == 1) {
        dock_sources::ToggleForegroundIme(lastExternalForeground);
        if (helper) SetTimer(helper, StatusTimer, 100, nullptr);
    } else if (command == 2) {
        dock_sources::SwitchKeyboardLayout(lastExternalForeground);
        if (helper) SetTimer(helper, StatusTimer, 150, nullptr);
    } else if (command == 3) {
        ShellExecuteW(nullptr, L"open", L"ms-settings:regionlanguage", nullptr, nullptr, SW_SHOWNORMAL);
    } else if (command == 4) {
        dock_sources::ToggleCapsLock();
        if (helper) SetTimer(helper, StatusTimer, 60, nullptr);
    } else if (command >= kMethodBase && command < kMethodBase + methods.size()) {
        dock_sources::ActivateInputMethod(methods[command - kMethodBase], lastExternalForeground);
        if (helper) SetTimer(helper, StatusTimer, 120, nullptr);
    }
}
control_center::DockSnapshot DockSession::Impl::PanelSnapshot() const {
    const auto now = GetTickCount64();
    const int left = pausedMs ? -static_cast<int>((pausedMs + 999) / 1000) :
        focusEnds > now ? static_cast<int>((focusEnds - now + 999) / 1000) : 0;
    return {trayStatus, liveNetwork.label, doNotDisturb, focusActive, panelFeed.Usage(), left, timerTotal,
            panelFeed.UpdatePending(), trayNotices};
}
void DockSession::Impl::PanelAction(control_center::Command command, int value) {
    if (stopped || !ready || gameIdle || activeSlot >= projected.size()) return;
    using Cmd = control_center::Command;
    if (command == Cmd::WindowsStart) {
        if (options.verification || !SmoothStart()) return;
        // The shortcut machine passes injected Win events to Explorer.
        // The next physical press still belongs to Smooth.
        OpenWindowsStart(false);
    } else if (command == Cmd::RefreshUsage) {
        panelFeed.Poll(helper, PanelFeedReady, true);
        UpdateTrayStatus();
    } else if (command == Cmd::Volume) {
        if (!liveAudio.available || !telemetryState) return;
        value = std::clamp(value, 0, 100);
        {
            std::lock_guard lock(telemetryState->mutex);
            telemetryState->desiredVolume = value;
            telemetryState->pendingVolumeDelta = 0;
            telemetryState->pendingMuteToggle = false;
        }
        telemetryState->cv.notify_one();
        liveAudio = {true, value == 0, value};
        UpdateTrayStatus();
    } else if (command == Cmd::Mute) {
        if (!liveAudio.available) return;
        liveAudio.muted = !liveAudio.muted;
        QueueAudioCommand(true, 0);
        UpdateTrayStatus();
    } else if (command == Cmd::Quiet) ToggleDoNotDisturb();
    else if (command == Cmd::Focus) SetFocus(!focusActive, value > 0 ? value : 25);
    else if (command == Cmd::TimerStart && !timerTotal) {
        const auto seconds = static_cast<UINT>(std::clamp(value, 1, 240)) * 60;
        if (RunCountdown(seconds * 1000)) timerTotal = seconds;
        UpdateTrayStatus();
    } else if (command == Cmd::TimerPause && timerTotal) {
        const auto now = GetTickCount64();
        if (pausedMs) RunCountdown(pausedMs);
        else if (focusEnds > now) {
            pausedMs = static_cast<UINT>(focusEnds - now);
            focusEnds = 0;
            KillTimer(helper, FocusTimer);
        }
        UpdateTrayStatus();
    } else if (command == Cmd::TimerEnd) {
        if (focusActive) SetFocus(false);
        else { StopCountdown(); UpdateTrayStatus(); }
    }
    else if (command == Cmd::NotificationCenter) {
        EndSummon();
        if (options.suppressTaskbarForStartMenu) options.suppressTaskbarForStartMenu();
        dock_sources::SendWinChord('N');
        systemNotifications.Wake();
        if (helper) {
            notificationFollowups = 4;
            SetTimer(helper, NotificationFollowupTimer, 600, nullptr);
        }
    }
    else if (command == Cmd::Settings) { if (openSettings) openSettings(); }
}
void DockSession::Impl::OpenPanel(bool background, std::size_t index, control_center::Page entry,
               WPARAM startPress) {
    if (stopped || gameIdle || !ready || options.verification || activeSlot >= projected.size()) return;
    launchpad.Hide();
    collectionPopup.Hide();
    auto& window = ActiveDock();
    const auto slot = activeSlot;
    control_center::PanelAnchor origin;
    origin.interactionDock = interactionDock;
    const bool start = entry == control_center::Page::Start;
    if (helper && (start || (entry == control_center::Page::Main && !background && !prefs.nativeSystemPanel)))
        panelFeed.CheckUpdates(helper, PanelFeedReady, true);
    // Only a fresh keyboard invocation owns a temporary reveal. A second
    // Win release or a stale press must never summon a hidden Dock.
    const bool revealOnOpen = start && index == DockWindow::None && !startPress &&
        !panelShortcut.Gestures()->Current() && (window.IsAutoHidden() || window.IsObscured());
    origin.entry = entry;
    if (entry == control_center::Page::Clock) {
        origin.notifications = &systemNotifications;
        origin.todos = options.todos;
        origin.media = options.media;
    }
    if (start && index == DockWindow::None) {
        const auto it = std::find_if(items.begin(), items.end(), [](const auto& item) {
            return item.kind == dock::Kind::StartMenu;
        });
        if (it != items.end()) index = static_cast<std::size_t>(it - items.begin());
    }
    if (!start) origin.capsule = window.StatusBounds();
    origin.bar = window.ScreenBounds();
    origin.edge = prefs.edge;
    origin.background = background;
    origin.dismissTrayNotice = [this](std::uint64_t id) { DismissTrayNotice(id); };
    origin.refreshUsageCountdowns = [this] {
        if (stopped || !ready) return;
        if (panelFeed.RefreshCountdowns()) quickPanel.Update(PanelSnapshot());
    };
    if (entry == control_center::Page::Usage) {
        if (helper) panelFeed.Poll(helper, PanelFeedReady);
        panelFeed.RefreshCountdowns();
    }
    origin.bounce = static_cast<unsigned>(prefs.bounce);
    if (!start && !IsRectEmpty(&origin.capsule) && slot < statusLayouts.size()) origin.layout = statusLayouts[slot];
    if (IsRectEmpty(&origin.capsule) && index < items.size()) origin.capsule = window.IconBounds(index);
    if (IsRectEmpty(&origin.capsule)) origin.capsule = origin.bar;
    SyncEmbeddedTray();
    const bool native = entry == control_center::Page::Main && (background ? nativeSystemTray : prefs.nativeSystemPanel);
    if (native && background && index < items.size()) {
        // The overflow belongs to the chevron. Windows quick settings still
        // use the whole status capsule for alignment on this monitor.
        const auto chevron = window.IconBounds(index);
        if (!IsRectEmpty(&chevron)) origin.capsule = chevron;
    }
    origin.dpi = DockMonitorDpi(origin.capsule, window.Handle());
    if (native) {
        if (options.onQuickPanelOpening) options.onQuickPanelOpening();
        quickPanel.ToggleNative(origin);
        return;
    }
    if (start) {
        origin.startGestures = panelShortcut.Gestures();
        origin.startPress = startPress;
        if (revealOnOpen) {
            origin.expanded = [this, slot, raised = false](bool expanded) mutable {
                if (slot >= projected.size() || slot >= docks.size() || stopped) return;
                if (expanded) {
                    if (summoned && summonedSlot == slot && docks[slot]->IsTemporarilySummoned()) return;
                    if (summoned) EndSummon();
                    RaiseDock(slot, false, true);
                    raised = summoned && smartSummoned && summonedSlot == slot;
                } else if (raised && summoned && smartSummoned && summonedSlot == slot) {
                    // Start owns this reveal. Hand it to normal hover tracking
                    // only if the user is still interacting with the Dock.
                    POINT cursor{};
                    if (GetCursorPos(&cursor) && !quickPanel.Contains(cursor) &&
                        (CursorNearSummonedDock(cursor) || DockInteractionActive())) return;
                    EndSummon();
                }
            };
        }
        origin.pins = prefs.startPins;
        origin.hidden = prefs.startHiddenPins;
        origin.savePins = [this](const auto& pins, const auto& hidden) {
            if (applying || stopped || !ready) return false;
            auto next = prefs;
            next.startPins = pins;
            next.startHiddenPins = hidden;
            if (!Save(next)) return false;
            prefs.startPins = std::move(next.startPins);
            prefs.startHiddenPins = std::move(next.startHiddenPins);
            return true;
        };
        origin.isDockPinned = [this](const std::wstring& path) {
            return StartDockPin(path).has_value();
        };
        origin.setDockPin = [this](const std::wstring& path, bool pin) {
            if (applying || stopped || !ready || path.empty() || options.verification) return false;
            auto savedPath = StartDockPin(path);
            if (pin == savedPath.has_value()) return true;
            if (pin) {
                if (prefs.pinned.size() >= dock::MaxPinned) return false;
                if (path.rfind(L"shell:AppsFolder\\", 0) == 0) savedPath = ShellLocationShortcut(path);
                else savedPath = OrganizerUtf8(path);
            }
            if (!savedPath || savedPath->empty()) return false;
            auto next = prefs;
            const auto change = pin ? dock::Pin(next, *savedPath, pathKey) : dock::Unpin(next, *savedPath, pathKey);
            if (change == dock::Change::Unchanged) return true;
            if (change != dock::Change::Changed) return false;
            const bool saved = Apply(std::move(next));
            Changed(saved);
            return saved;
        };
        origin.showShellMenu = [this](HWND owner, POINT point, const std::wstring& shellPath) {
            if (stopped || !ready || !IsWindow(owner) || shellPath.empty() || options.verification) return false;
            return ShowOrganizerShellContextMenu(owner, point, {shellPath});
        };
    } else {
        origin.statusOwner = window.Handle();
        origin.returnCapsule = [this, slot] {
            if (slot >= projected.size() || slot >= docks.size() || docks[slot]->IsAutoHidden()) return RECT{};
            return docks[slot]->StatusBounds();
        };
        origin.expanded = [this, slot](bool expanded) {
            if (slot < docks.size()) docks[slot]->SetStatusExpanded(expanded);
            if (!expanded && !trayNotices.empty()) recheckAttention = true;
            if (!expanded && dismissOnStatusReturn && summoned && summonedSlot == slot) EndSummon();
        };
    }
    origin.opening = options.onQuickPanelOpening;
    origin.quickTileOrder = prefs.quickTileOrder;
    origin.saveQuickTiles = [this](const std::vector<std::string>& order) {
        if (applying || stopped || !ready) return false;
        auto next = prefs;
        next.quickTileOrder = order;
        if (!Save(next)) return false;
        prefs.quickTileOrder = std::move(next.quickTileOrder);
        return true;
    };
    origin.order = prefs.trayOrder;
    origin.saveOrder = [this](const control_center::TrayOrder& order) {
        if (applying || stopped || !ready) return false;
        auto next = prefs;
        next.trayOrder = order;
        // A drop only changes the panel order. Do not rebuild the Dock,
        // invalidate the foreground window or poll devices for this edit.
        if (!Save(next)) return false;
        prefs.trayOrder = std::move(next.trayOrder);
        return true;
    };
    // Opening another panel replaces any in-flight click-away.
    dismissOnStatusReturn = false;
    const bool handled = quickPanel.Toggle(std::move(origin), PanelSnapshot(), [this, slot](auto command, int value) {
        if (stopped || !ready || slot >= projected.size()) return;
        activeSlot = slot;
        PanelAction(command, value);
    });
    if (handled) SyncTelemetryOptions(true);
    else diag::Log("dock", "Unable to present Smooth control center");
}
void DockSession::Impl::CheckPendingLaunch(HWND announced) {
    if (pendingLaunch.pin.empty()) return;
    if (!pendingLaunch.Active(GetTickCount64())) { pendingLaunch = {}; return; }
    const HWND foreground = announced ? announced : GetForegroundWindow();
    if (OwnIgnoredForeground(foreground)) return;
    const HWND target = dock_sources::LaunchedForeground(pendingLaunch.target, foreground);
    // Out-of-context activation events can arrive after an Alt+Tab.
    // Consume the original request but never minimize the new foreground.
    if (!target || !pendingLaunch.Arrived(GetTickCount64()) ||
        !dock_sources::OwnsDockForeground(target, GetForegroundWindow())) return;
    // Never block this STA on an application that is still starting.
    ShowWindowAsync(target, SW_MINIMIZE);
    QueueRunningRefresh();
}
void DockSession::Impl::OpenPinnedTarget(const dock::Item& item, const std::string& target, bool middle) {
    const char* source = ItemMatchesAttentionSource(item, "wechat") ? "wechat"
        : ItemMatchesAttentionSource(item, "qq") ? "qq" : nullptr;
    if (options.verification || !options.openTrayApp) source = nullptr;
    // A click before the first background sample must still take effect now.
    // Never coalesce a second click or defer a launch across a settings change.
    const bool trayRunning = source && (liveTrayPresenceReady
        ? (std::string_view(source) == "wechat" ? liveTrayPresence.wechat : liveTrayPresence.qq)
        : dock_sources::IsTrayAppRunning(source));
    bool requested = false;
    if (trayRunning) {
        if (options.suppressTaskbarForStartMenu) options.suppressTaskbarForStartMenu();
        requested = options.openTrayApp(source);
    } else if (dock_sources::IsWindowsSettings(target)) {
        requested = OpenOrganizerTarget(L"ms-settings:");
    } else {
        requested = OpenDesktopApplication(OrganizerWide(item.path));
    }
    if (requested && !middle) {
        const auto key = pathKey(target);
        if ((key.size() > 4 && key.compare(key.size() - 4, 4, ".exe") == 0) || key.rfind("shell:appsfolder", 0) == 0) {
            pendingLaunch = {pathKey(item.path), target, GetTickCount64()};
            if (helper && !gameIdle) SetTimer(helper, StatusTimer, StatusPollMs, nullptr);
        }
    }
    if (helper) SetTimer(helper, SettleTimer, middle ? 500 : 600, nullptr);
}
void DockSession::Impl::Activate(std::size_t index) {
    if (index >= items.size()) return;
    const auto item = items[index];
    // The same application may have a fixed icon and a running icon. A direct
    // click should use the very slot that was clicked, even on another screen.
    minimizeClick = {};
    if (prefs.minimizeToDock && !gameIdle && (item.kind == dock::Kind::Running ||
        item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Window || item.kind == dock::Kind::Lume))
        minimizeClick = {activeSlot, index, GetTickCount64(), dock::MotionKey(item)};
    const HWND foreground = GetForegroundWindow();
    if (item.kind != dock::Kind::Pinned) pendingLaunch = {};
    if (item.attention) ClearAttentionForItem(item);
    if (item.kind != dock::Kind::Network && item.kind != dock::Kind::Volume &&
        item.kind != dock::Kind::Battery && item.kind != dock::Kind::NotificationArea &&
        item.kind != dock::Kind::SystemTray && item.kind != dock::Kind::Clock &&
        item.kind != dock::Kind::StartMenu) quickPanel.Hide();
    if (item.kind != dock::Kind::Collection) collectionPopup.Hide();
    switch (item.kind) {
    case dock::Kind::Collection: ShowCollection(item.path.substr(11)); return;
    case dock::Kind::NotificationArea: OpenNotificationArea(index); return;
    case dock::Kind::Network:
    case dock::Kind::Volume:
    case dock::Kind::Battery:
    case dock::Kind::SystemTray: OpenPanel(false, index); return;
    case dock::Kind::Launchpad: ToggleLaunchpad(); return;
    case dock::Kind::StartMenu:
        if (SmoothStart()) OpenPanel(false, index, control_center::Page::Start, panelShortcut.Gestures()->TakePointer());
        else {
            quickPanel.Hide();
            if (prefs.startMenuUsesLaunchpad && prefs.launchpadEnabled) ToggleLaunchpad();
            else OpenWindowsStart(false);
        }
        return;
    case dock::Kind::ImeIndicator:
        if (!options.verification) {
            POINT cursor{};
            GetCursorPos(&cursor);
            const RECT rect = ActiveDock().IconBounds(index);
            const bool onRightHalf = !prefs.showImeBadge || (dock::Vertical(prefs.edge)
                ? cursor.y >= (rect.top + rect.bottom) / 2
                : cursor.x >= (rect.left + rect.right) / 2);
            if (trayStatus.capsLock && (trayStatus.imeBadge.empty() || onRightHalf)) {
                dock_sources::ToggleCapsLock();
                if (helper) SetTimer(helper, StatusTimer, 60, nullptr);
            } else if (!trayStatus.imeBadge.empty() && onRightHalf) {
                dock_sources::ToggleForegroundIme(lastExternalForeground);
                if (helper) SetTimer(helper, StatusTimer, 100, nullptr);
            } else {
                OpenImeMenu(index, cursor);
            }
        }
        return;
    case dock::Kind::Clock:
        OpenPanel(false, index, control_center::Page::Clock);
        return;
    case dock::Kind::Lume:
        launchpad.Hide();
        ActivateManager(true, foreground);
        SetTimer(helper, SettleTimer, 600, nullptr);
        return;
    case dock::Kind::Pinned: {
        launchpad.Hide();
        const bool newInstance = GetKeyState(VK_SHIFT) < 0;
        const auto pin = pathKey(item.path);
        if (newInstance) pendingLaunch = {};
        else if (pendingLaunch.Repeat(pin, GetTickCount64())) {
            CheckPendingLaunch();
            if (pendingLaunch.withdraw && helper) SetTimer(helper, StatusTimer, 35, nullptr);
            return;
        }
        if (dock_sources::IsLocalDirectory(item.path) && !newInstance) {
            ShowFolderFlyout(item.path, index);
            return;
        }
        const auto target = !item.runningProgram.empty() ? item.runningProgram :
            item.orderIndex < targets.size() ? targets[item.orderIndex] : item.path;
        if (newInstance) {
            if (dock_sources::IsWindowsSettings(target)) OpenOrganizerTarget(L"ms-settings:");
            else OpenDesktopApplication(OrganizerWide(item.path));
            SetTimer(helper, SettleTimer, 500, nullptr);
            return;
        }
        // Resolve against the live task list even before the running
        // strip catches up, including pins already lit by a tray icon.
        if (!dock_sources::ActivateProgram(target, foreground, item.runningProgram.empty()))
            OpenPinnedTarget(item, target, false);
        else SetTimer(helper, SettleTimer, 600, nullptr);
        return;
    }
    case dock::Kind::Running:
        launchpad.Hide();
        if (GetKeyState(VK_SHIFT) < 0 && !item.path.empty() && !IsLumePath(item.path)) {
            OpenDesktopApplication(OrganizerWide(item.path));
            SetTimer(helper, SettleTimer, 500, nullptr);
            return;
        }
        // A running entry only switches windows. A stale entry or a focus
        // refusal must never start another instance.
        if (IsLumePath(item.path)) ActivateManager(false, foreground);
        else dock_sources::ActivateProgram(item.path, foreground);
        SetTimer(helper, SettleTimer, 600, nullptr);
        return;
    case dock::Kind::Window:
        launchpad.Hide();
        dock_sources::ActivateWindow(item.window, foreground);
        SetTimer(helper, SettleTimer, 40, nullptr);
        return;
    case dock::Kind::Separator: return;
    }
}
void DockSession::Impl::ClosePreviewWindow(std::uint64_t handle) {
    if (stopped || !ready || !handle) return;
    const HWND hwnd = reinterpret_cast<HWND>(handle);
    if (IsWindow(hwnd)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (helper) SetTimer(helper, SettleTimer, 220, nullptr);
}
void DockSession::Impl::QueueAudioCommand(bool toggleMute, int volumeDelta) {
    if (!telemetryState) return;
    {
        std::lock_guard lock(telemetryState->mutex);
        if (toggleMute) telemetryState->pendingMuteToggle = !telemetryState->pendingMuteToggle;
        if (volumeDelta != 0) {
            telemetryState->pendingVolumeDelta = std::clamp(telemetryState->pendingVolumeDelta + volumeDelta, -100, 100);
        }
    }
    telemetryState->cv.notify_one();
}
void DockSession::Impl::HandleWheel(std::size_t index, int delta) {
    if (stopped || !ready || options.verification || delta == 0) return;
    if (index >= items.size() || items[index].kind != dock::Kind::Volume) volumeWheel = {};
    if (index == DockWindow::None || index >= items.size()) {
        dock_sources::SwitchVirtualDesktop(delta > 0 ? -1 : 1);
        return;
    }
    const auto& item = items[index];
    if (item.kind == dock::Kind::Clock && GetKeyState(VK_CONTROL) < 0) {
        dock_sources::SwitchVirtualDesktop(delta > 0 ? -1 : 1);
        return;
    }
    if (item.kind == dock::Kind::Volume) {
        const int step = volumeWheel.Steps({control_center::Command::Volume}, delta);
        if (!step) return;
        if (liveAudio.available) {
            liveAudio.volume = std::clamp(liveAudio.volume + step, 0, 100);
            if (liveAudio.volume > 0 && liveAudio.muted && step > 0) liveAudio.muted = false;
            else if (liveAudio.volume == 0 && !liveAudio.muted && step < 0) liveAudio.muted = true;
            volumeHudActive = true;
            if (helper) SetTimer(helper, VolumeHudTimer, 1100, nullptr);
            UpdateTrayStatus();
        }
        QueueAudioCommand(false, step);
        return;
    }
    if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) {
        const auto& target = !item.runningProgram.empty() ? item.runningProgram :
            !item.target.empty() ? item.target : item.path;
        if (target.empty() || IsLumePath(target)) return;
        const auto windows = dock_sources::ProgramWindowsFor(target,
            item.kind == dock::Kind::Pinned && item.runningProgram.empty());
        if (windows.size() < 2) return;
        const HWND fg = GetForegroundWindow();
        std::size_t cur = 0;
        bool found = false;
        for (std::size_t i = 0; i < windows.size(); ++i) {
            if (reinterpret_cast<HWND>(windows[i].handle) == fg) { cur = i; found = true; break; }
        }
        const std::size_t next = !found ? 0
            : (delta > 0 ? (cur + 1) % windows.size() : (cur + windows.size() - 1) % windows.size());
        dock_sources::FocusWindow(windows[next].handle);
    }
}
void DockSession::Impl::MiddleActivate(std::size_t index) {
    if (stopped || !ready || index >= items.size()) return;
    const auto item = items[index];
    switch (item.kind) {
    case dock::Kind::Clock:
        if (!options.verification) {
            EndSummon();
            dock_sources::SendWinChord('D');
        }
        return;
    case dock::Kind::Volume:
        if (!options.verification) {
            if (liveAudio.available) {
                liveAudio.muted = !liveAudio.muted;
                volumeHudActive = true;
                if (helper) SetTimer(helper, VolumeHudTimer, 1100, nullptr);
                UpdateTrayStatus();
            }
            QueueAudioCommand(true, 0);
        }
        return;
    case dock::Kind::Pinned: {
        launchpad.Hide();
        if (dock_sources::IsLocalDirectory(item.path)) {
            collectionPopup.Hide();
            OpenOrganizerTarget(OrganizerWide(item.path));
            return;
        }
        const auto target = !item.runningProgram.empty() ? item.runningProgram :
            item.orderIndex < targets.size() ? targets[item.orderIndex] : item.path;
        OpenPinnedTarget(item, target, true);
        return;
    }
    case dock::Kind::Running:
        launchpad.Hide();
        if (IsLumePath(item.path)) ActivateManager(true);
        else if (!item.path.empty()) OpenDesktopApplication(OrganizerWide(item.path));
        if (helper) SetTimer(helper, SettleTimer, 500, nullptr);
        return;
    case dock::Kind::Window:
        if (item.window) ClosePreviewWindow(item.window);
        return;
    default:
        return;
    }
}
}  // namespace lume::shell
