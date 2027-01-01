#pragma once
#include <winsock2.h>
#include <iptypes.h>
#include "apps/shell/dock_session.h"
#include "apps/shell/dock_ime_target.h"
#include "apps/shell/dock_refresh_policy.h"
#include "apps/shell/dock_telemetry_demand.h"
#include "core/dock/dock_launch.h"
#include "platform/windows/dock/dock_foreground.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/tray_attention.h"
#include "platform/windows/control_center/panel_feed.h"
#include "platform/windows/control_center/panel_shortcut.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_summon_edge.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/organizer/desktop_application_open.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/dock_menu_glass.h"
#include "platform/windows/widget_ui/gdiplus_runtime.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "vendor/nlohmann/json.hpp"
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <imm.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <map>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace lume::shell::dock_session_internal {
inline constexpr UINT OpenControlCenter = WM_APP + 0x7bd;
inline constexpr UINT OpenSmoothStart = WM_APP + 0x7be, PanelFeedReady = WM_APP + 0x7bf;
inline constexpr UINT ToggleGameDock = WM_APP + 0x7c0;
inline constexpr UINT IconsUpdated = WM_APP + 0x7b1, SummonedDockDismissed = WM_APP + 0x7b6;
inline constexpr UINT EdgeSummonRequested = WM_APP + 0x7b7, EdgeSummonCancelled = WM_APP + 0x7b8;
inline constexpr UINT SystemNotificationsUpdated = WM_APP + 0x7ba, TelemetryUpdated = WM_APP + 0x7bb;
inline constexpr UINT DesktopChangedMessage = WM_APP + 0x7bc;
inline constexpr UINT_PTR SettleTimer = 0x7b2, PollTimer = 0x7b3;
inline constexpr UINT_PTR EdgeSummonTimer = 0x7b8;
inline constexpr UINT_PTR SmartHideTimer = 0x7ba;
inline constexpr UINT_PTR StatusTimer = 0x7bb;
inline constexpr UINT_PTR NotificationFollowupTimer = 0x7bc;
inline constexpr UINT_PTR VolumeHudTimer = 0x7bd;
inline constexpr UINT_PTR FocusTimer = 0x7be;
inline constexpr UINT_PTR RunningRefreshTimer = 0x7bf;
inline constexpr UINT EdgeSummonDwellMs = 75;
inline constexpr UINT SmartHidePollMs = 160;
inline constexpr UINT StatusPollMs = 300;
inline constexpr ULONGLONG SmartHideLeaveMs = 180;
inline constexpr int SummonHotkeyId = 0x7b6;
inline constexpr int LaunchpadHotkeyId = 0x7b7;
// LumeWidgetMenu command codes for the Dock menus.
enum Command : UINT {
    Close = 1, CloseWindow = 24, NoMaterial = 7, Liquid = 8, Frosted = 9, Settings = 11,
    Pin = 20, Unpin = 21, Reveal = 22, RemoveAdded = 23, AddFiles = 30, AddFolders = 31,
    NewCollectionCommand = 40, RenameCollectionCommand = 40, DeleteCollectionCommand = 41,
    RemoveFromCollectionCommand = 42
};
// The shared widget menu draws with GDI+; initialized once per process.
template<class Show> UINT Menu(Show show) {
    if (!lume::widget_ui::EnsureGdiplusStarted()) return 0;
    return show();
}
void RevealPath(const std::string& path);
std::string StemLower(std::string_view path);
bool MatchesAttentionSourceName(std::string_view stemOrName, std::string_view source);
bool ItemMatchesAttentionSource(const dock::Item& item, std::string_view source);
bool OwnIgnoredForeground(HWND hwnd);
}  // namespace lume::shell::dock_session_internal

namespace lume::shell {
struct DockSession::Impl {
    HINSTANCE instance;
    DockSessionOptions options;
    Notify notify;
    std::function<void()> openManager, openSettings;
    std::function<bool()> managerVisible;
    MaterialSelectionHandler materialSelection;
    platform::windows::LocalSettingsFileStore local;
    settings::IFileStore& files;
    dock::TextKey pathKey = platform::windows::dock_sources::PathKey, searchKey = platform::windows::dock_sources::SearchKey;
    dock::Preferences prefs;
    bool nativeSystemTray = false;
    void SyncEmbeddedTray() {
        quickPanel.SetEmbedTray(prefs.embedTrayInControlCenter && !prefs.nativeSystemPanel && !nativeSystemTray);
    }
    std::vector<std::string> targets;
    dock::PendingDockLaunch pendingLaunch;
    void OpenPinnedTarget(const dock::Item& item, const std::string& target, bool middle);
    std::set<std::string> trayPrograms;
    bool runningRefreshQueued = false;
    std::map<std::string, std::string> startDockPins;
    std::vector<dock::Item> items;
    std::string load = "fresh", error;
    std::string lumePath;
    std::string collectionId;
    std::uint64_t categoryEditorGeneration = 0;
    std::string categoryEditorId;
    std::map<std::string, std::string> categoryEditorPaths;
    std::string popupId;
    std::string popupFolderPath;
    bool stopped = false, applying = false, ready = false, gameIdle = false;
    // Policy suspension includes remote sessions, power saving and the
    // post-game grace period. Only a real foreground match owns bare Win.
    bool policyIdle = false;
    HWND gameWindow = nullptr, interactionDock = nullptr;
    DWORD gamePid = 0;
    bool keepAwake = false;
    bool doNotDisturb = false;
    std::function<void(bool)> onDoNotDisturbToggle;
    std::string launchpadHotkeyStr = "Alt+Space";
    bool launchpadHotkeyRegistered = false;
    bool launchpadDesktopValid = false;
    std::optional<std::vector<dock::Entry>> firstPage;
    ULONG desktopWatchId = 0;
    HPOWERNOTIFY energySaverNotify = nullptr;
    HPOWERNOTIFY powerSavingNotify = nullptr;
    platform::windows::dock_sources::ImeStatus liveIme;
    bool liveImeReady = false;
    using RunningSnapshot = std::shared_ptr<const std::vector<dock::RunningApp>>;
    RunningSnapshot cachedRunningApps, minimizeApps;
    struct MinimizeClick {
        std::size_t monitor = 0, item = 0;
        ULONGLONG at = 0;
        std::string identity;
    } minimizeClick;
    struct MinimizePulseTarget {
        std::size_t slot = 0, item = 0;
        std::string identity;
        bool restore = false;
        bool valid = false;
    };
    RECT MinimizeDestination(HWND source, MinimizePulseTarget* pulseTarget = nullptr) const;
    std::shared_ptr<std::atomic_bool> iconCallbackAlive = std::make_shared<std::atomic_bool>(true);
    struct PendingMenu {
        UINT_PTR token;
        HWND owner;
        POINT point;
        dock::Item item;
        platform::windows::DockShellMenuOptions options;
    };
    std::optional<PendingMenu> pendingMenu;
    static inline thread_local UINT_PTR nextMenuToken = 0;
    // Restoration can fail before the helper exists. Its retry must outlive
    // teardown of a partially constructed Dock, but never the session.
    static inline thread_local std::map<UINT_PTR, Impl*> restoreTimers;
    UINT_PTR restoreTimer = 0;
    unsigned restoreAttempts = 0;
    std::vector<std::string> launchpadDesktop;
    platform::windows::control_center::TrayNotices trayNotices;
    bool recheckAttention = false;
    std::map<std::string, ULONGLONG> attentionApps;
    std::map<std::string, ULONGLONG> attentionSources;
    std::map<std::uint64_t, ULONGLONG> attentionWindows;
    platform::windows::dock_sources::SystemNotificationWatcher systemNotifications;
    ULONGLONG lastNotificationWakeAt = 0;
    unsigned notificationFollowups = 0;
    platform::windows::dock_sources::LiveAudioStatus liveAudio;
    platform::windows::dock_sources::LiveBatteryStatus liveBattery;
    platform::windows::dock_sources::LiveNetworkStatus liveNetwork;
    platform::windows::dock_sources::TrayAppPresence liveTrayPresence;
    bool liveTrayPresenceReady = false;
    bool reloadIconLinks = false;
    bool liveLightTheme = false;
    bool volumeHudActive = false;
    platform::windows::control_center::SliderWheel volumeWheel;
    ULONGLONG audioCheckedAt = 0, batteryCheckedAt = 0, networkCheckedAt = 0, themeCheckedAt = 0;

    struct TelemetryShared {
        std::mutex mutex;
        std::condition_variable cv;
        bool stop = false;
        bool paused = false;
        bool wakeNow = false;
        bool wakeBattery = false;
        bool windowEvents = false;
        bool wakeIme = false;
        bool wakeRunning = false;
        bool requestDesktop = false;
        std::optional<std::vector<std::string>> desktop;
        bool pendingMuteToggle = false;
        int pendingVolumeDelta = 0;
        int desiredVolume = -1;
        bool HasAudioCommand() const { return pendingMuteToggle || pendingVolumeDelta != 0 || desiredVolume >= 0; }
        bool wantAudio = true;
        bool wantBattery = true;
        bool wantNetwork = true;
        bool wantIme = true;
        HWND target = nullptr;
        DockImeTarget<HWND> imeTarget;
        platform::windows::dock_sources::LiveAudioStatus audio;
        platform::windows::dock_sources::LiveBatteryStatus battery;
        platform::windows::dock_sources::LiveNetworkStatus network;
        platform::windows::dock_sources::TrayAppPresence trayPresence;
        platform::windows::dock_sources::ImeStatus ime;
        RunningSnapshot runningApps;
        bool lightTheme = false;
        DockTelemetryDemand demand;
        std::vector<std::wstring> changedRecycleIcons;
        bool ready = false;
        bool batteryChanged = false;
        bool trayChanged = false;
    };
    std::shared_ptr<TelemetryShared> telemetryState;
    std::thread telemetryThread;

    HWND helper = nullptr;
    HWND shellHookWindow = nullptr;
    UINT shellHookMessage = 0;
    HWND lastExternalForeground = nullptr;
    struct MouseHookState {
        std::mutex mutex;
        HWND helper = nullptr;
        bool wantsEdge = false, summoned = false, resetEdge = false, cancelPending = false, taskbarHidden = false;
        dock::Edge edge = dock::Edge::Bottom;
        std::shared_ptr<const std::vector<platform::windows::DisplayMonitor>> projected;
        std::shared_ptr<const std::vector<RECT>> dockSpans;
        std::optional<POINT> resetCursor;
    };
    struct MouseHookStartSync {
        std::mutex mutex;
        std::condition_variable cv;
        bool ready = false;
        bool ok = false;
        bool cancelled = false;
        bool exited = false;
        DWORD tid = 0;
    };
    std::shared_ptr<MouseHookState> mouseState = std::make_shared<MouseHookState>();
    std::shared_ptr<MouseHookStartSync> mouseSync;
    std::thread mouseThread;
    std::atomic<DWORD> mouseThreadId{0};
    std::atomic_bool mouseHookOk{false};
    static inline thread_local std::shared_ptr<MouseHookState> hookState;
    static inline thread_local platform::windows::DockSummonEdge hookEdge;
    static inline thread_local HHOOK hookHandle = nullptr;
    static inline thread_local std::optional<std::size_t> hookPendingSlot;
    HWINEVENTHOOK hook = nullptr, minimizeHook = nullptr, foregroundHook = nullptr;
    bool summonCapturing = false, summoned = false, smartSummoned = false, summonHotkeyRegistered = false, lastSyncedTaskbarHidden = false;
    std::optional<std::size_t> pendingEdgeSummon;
    bool dismissOnStatusReturn = false;
    ULONGLONG edgeSummonAt = 0, smartLeaveAt = 0;
    // Cover of the music playing elsewhere, polled at most once a second.
    std::optional<NowPlaying> playing;
    ULONGLONG playingCheckedAt = 0;
    platform::windows::DockSystemTrayStatus trayStatus;
    platform::windows::control_center::QuickPanel quickPanel;
    platform::windows::control_center::PanelShortcut panelShortcut;
    platform::windows::control_center::PanelFeed panelFeed;
    std::vector<platform::windows::DockStatusLayout> statusLayouts;
    bool focusActive = false, focusSetQuiet = false;
    ULONGLONG focusEnds = 0;
    UINT pausedMs = 0, timerTotal = 0;
    bool panelTelemetry = false;
    unsigned iconPixels = 0;
    platform::windows::OrganizerIconCache& icons = platform::windows::SharedOrganizerIconCache();
    enum class Artwork { Launchpad, ControlCenter, SystemTray, Count };
    struct ArtworkSlot { std::shared_ptr<const platform::windows::WidgetBitmap> bitmap; bool attempted = false; };
    std::array<ArtworkSlot, static_cast<std::size_t>(Artwork::Count)> artwork;
    std::filesystem::path artworkDirectory;
    std::shared_ptr<std::atomic_bool> iconNotificationPending = std::make_shared<std::atomic_bool>(false);
    std::vector<std::unique_ptr<platform::windows::DockWindow>> docks;
    std::vector<platform::windows::DisplayMonitor> screens, projected;
    ULONGLONG checkedScreens = 0;
    std::size_t activeSlot = 0, summonedSlot = 0;
    platform::windows::LaunchpadWindow launchpad;
    platform::windows::LaunchpadWindow collectionPopup;
    static inline Impl* current = nullptr;
    std::map<std::string, bool> recycleBins;
    using MenuAction = platform::windows::DockShellMenuAction;
    struct MenuHoverGuard {
        Impl* self;
        explicit MenuHoverGuard(Impl* s) : self(s) {
            if (self && self->activeSlot < self->docks.size())
                self->docks[self->activeSlot]->SetContextMenuOpen(true);
        }
        ~MenuHoverGuard() {
            if (self) self->ReleaseMenuHover();
        }
    };

    template<class Predicate>
    bool EraseTrayNotices(Predicate remove) {
        const auto old = trayNotices.size();
        trayNotices.erase(std::remove_if(trayNotices.begin(), trayNotices.end(), remove), trayNotices.end());
        return old != trayNotices.size();
    }

    // --- dock_session.cpp ---
    static bool SameRunningApps(const std::vector<dock::RunningApp>& a, const std::vector<dock::RunningApp>& b);
    void StartTelemetryWorker();
    void RefreshPowerStatus();
    void SyncTelemetryOptions(bool wake = false, bool crossedOtherWindow = false, bool wakeRunning = false);
    void StopTelemetryWorker();
    void PullTelemetrySnapshot();
    platform::windows::DockWindow& ActiveDock() const;
    platform::windows::DockWindowPorts Ports(std::size_t slot);
    std::vector<platform::windows::DisplayMonitor> ReadScreens() const;
    static int Primary(const std::vector<platform::windows::DisplayMonitor>& inventory);
    static std::string ScreenIdentity(const std::vector<platform::windows::DisplayMonitor>& inventory, int screen);
    void BindLegacyScreen();
    int SelectedScreen(const std::vector<platform::windows::DisplayMonitor>& inventory) const;
    std::vector<platform::windows::DisplayMonitor> Targets() const;
    void StopDocks();
    bool DragHover(POINT point, bool shortcut = true);
    Impl(HINSTANCE i, DockSessionOptions o, Notify n, std::function<void()> manager, std::function<void()> settings,
         std::function<bool()> visible, settings::IFileStore* f);
    void EnsureDesktopPaths();
    void RequestDesktopPaths();
    void ExecuteQuickCommand(dock::QuickCommandId cmd);
    void ToggleKeepAwake();
    bool RunCountdown(UINT duration);
    void StopCountdown();
    void SetFocus(bool active, int minutes = 25);
    void ToggleDoNotDisturb();
    void PreviewWindowMenu(std::uint64_t handle, POINT point);
    void ShowFolderFlyout(const std::string& folderPath, std::size_t index);
    platform::windows::LaunchpadPorts PopupPorts();
    bool OnDock(const std::string& id) const;
    void ShowCollection(const std::string& id);
    void SyncPopup();
    void CollectionMenu(const std::string& id, HWND owner, POINT point);
    void PopupMenu(POINT point);
    bool DropMember(const dock::Entry& entry, POINT point, const std::string& id);
    void PopupEntryMenu(const dock::Entry& entry, POINT point);
    ~Impl();
    bool Runtime(const dock::Preferences& value);
    void SetGameIdle(bool idle, HWND foregroundGame);
    void SyncGameIdle();
    bool OwnsGameInteraction(HWND foreground) const;
    void ToggleGameInteraction();
    void CancelRestore();
    static void CALLBACK RetryRestore(HWND, UINT, UINT_PTR timer, DWORD);
    void ScheduleRestore();
    bool Restore(bool retry = false);
    bool Apply(dock::Preferences next, std::optional<bool> trayChoice = {});
    void Changed(bool saved);
    void Update(dock::Preferences next);
    void Shutdown();

    // --- dock_session_actions.cpp ---
    void Load();
    bool SaveTrayChoice(bool native);
    bool Save(const dock::Preferences& value);
    static platform::windows::DockAppearance Look(const dock::Preferences& value);
    static void ResetLook(dock::Preferences& value);
    std::optional<bool> WindowAnimations(std::optional<bool> request = {}) const;
    bool Running() const;
    std::wstring State(bool applied = false, bool saved = false) const;
    std::shared_ptr<const platform::windows::WidgetBitmap> DockArtwork(Artwork id);
    std::shared_ptr<const platform::windows::WidgetBitmap> Icon(const dock::Item& item);
    void UpdateIcons();
    void ResolveTargets();
    std::optional<std::string> StartDockPin(const std::wstring& path) const;
    std::size_t ResolveDockItem(std::size_t index) const;
    bool Refresh(bool force = false);
    RECT LaunchpadAnchorBounds() const;
    bool LaunchpadHotkeyBlocked() const;
    void TriggerLaunchpad();
    void SetDoNotDisturbCallback(std::function<void(bool)> onToggle, bool initialState);
    void SetLaunchpadHotkey(const std::string& hotkey);
    bool ToggleLaunchpad();
    void OpenWindowsStart(bool quickLinks);
    void OpenNotificationArea(std::size_t index);
    void ActivateManager(bool openIfClosed, HWND foreground = GetForegroundWindow());
    void OpenImeMenu(std::size_t index, POINT fallbackPoint);
    platform::windows::control_center::DockSnapshot PanelSnapshot() const;
    void PanelAction(platform::windows::control_center::Command command, int value);
    void OpenPanel(bool background, std::size_t index,
                   platform::windows::control_center::Page entry = platform::windows::control_center::Page::Main,
                   WPARAM startPress = 0);
    void CheckPendingLaunch(HWND announced = nullptr);
    void Activate(std::size_t index);
    void ClosePreviewWindow(std::uint64_t handle);
    void QueueAudioCommand(bool toggleMute, int volumeDelta);
    void HandleWheel(std::size_t index, int delta);
    void MiddleActivate(std::size_t index);

    // --- dock_session_events.cpp ---
    bool WantsSmartEdgeReveal() const;
    bool WantsEdgeSummon() const;
    void SyncMouseHookState(bool resetEdge = false, bool cancelPending = false);
    bool EnsureSummonMouseHook();
    void ReleaseSummonMouseHook();
    void CancelEdgeSummon();
    void ResetSummonEdge();
    bool SmoothStart() const;
    void SyncPanelShortcut();
    void UpdateLaunchpadHotkey();
    void UpdateSummonTriggers(bool resetEdge = false);
    void StopSmartHidePoll();
    bool CursorNearSummonedDock(POINT cursor) const;
    bool DockInteractionActive() const;
    void PollSmartHide();
    void EndSummon();
    void DismissSummonedDock(POINT point);
    void RaiseDock(std::size_t slot, bool allowFullscreen, bool smartAutoHide = false);
    void BeginShortcutSummon();
    void BeginEdgeSummon(bool dwellElapsed);
    bool HitSummonedDock(POINT point) const;
    static LRESULT CALLBACK SummonMouse(int code, WPARAM message, LPARAM data);
    void DismissTrayNotice(std::uint64_t id);
    void ClearAllTrayAttention();
    void ObserveImeForeground(HWND announced = nullptr);
    bool ClockVisible() const {
        return prefs.showStatusCapsule && (prefs.showClock || dock::StatusDate(prefs));
    }
    void UpdateTrayStatus();
    bool PruneAttention();
    void ClearAttentionForItem(const dock::Item& item);
    bool EraseAttentionForWindow(HWND hwnd);
    void ClearAttentionForWindow(HWND hwnd);
    void MarkAttentionWindow(HWND hwnd);
    void NotifyAttention(std::string source, DWORD pid, HWND flash = nullptr,
                         const platform::windows::control_center::TrayItem* icon = nullptr, std::wstring detail = {});
    void ClearAttentionSource(const std::string& source);
    void QueueRunningRefresh();
    void TrayProgramsChanged(const std::vector<std::wstring>& programs);
    static LRESULT CALLBACK ShellHookProc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
    void CreateShellHook();
    void DestroyShellHook();
    bool CreateHelper();
    void ReleaseMenuHover();
    void DestroyHelper(bool keepIcons = false);
    static void CALLBACK ForegroundEvent(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD);
    static void CALLBACK WindowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD);
    std::shared_ptr<const platform::windows::WidgetBitmap> Cover(const dock::Item& item);
    static LRESULT CALLBACK HelperProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l);

    // --- dock_session_menus.cpp ---
    void Discard(const dock::Item& item);
    bool RecycleBinItem(const std::string& path);
    bool IsLumePath(std::string_view path) const;
    std::optional<std::string> PinPath(const std::string& path);
    bool RequestMenuMaterial(UINT command);
    std::wstring ContextPath(const dock::Item& item) const;
    platform::windows::DockShellMenuOptions IconMenuOptions(const dock::Item& item, bool shellItem) const;
    bool UseMenuOwner(HWND owner);
    void ExecuteIconMenu(const PendingMenu& menu, MenuAction action);
    bool LocalIconMenu(PendingMenu menu, bool shell = false);
    void FinishDockShellMenu(UINT_PTR token, MenuAction action);
    void ExecuteStartQuickCommand(UINT command);
    void OpenStartQuickMenu(std::size_t index, POINT point);
    void DockMenu(std::size_t index, POINT point);
    void ApplyDockMenuCommand(UINT command, const std::optional<dock::Item>& item);
    void EntryMenu(const dock::Entry& entry, POINT point);
    void OpenEntry(const dock::Entry& entry);
    void BackCollection();
    void CreateNewCollection(bool onDock = false);
    void DeleteCollection(const std::string& id);
    void RenameCollectionEntry(const std::string& id, const std::string& title);
    void ArrangeLaunchpad(std::vector<std::string> order);
    bool MoveIntoCollection(const dock::Entry& entry, const std::string& id);
    bool RemoveCollectionMember(const dock::Entry& entry);
    bool DropIntoCollection(const std::vector<std::string>& paths, const std::string& id);
    bool DropPathsToLaunchpad(const std::vector<std::string>& paths, const std::string& category = {});
    std::vector<dock::Entry> ApplicationEntries();
    dock::Change SeedCategories(dock::Preferences& next);
    std::vector<dock::Entry> CategoryEntries(const std::string& id);
    std::wstring CategoryEditor(const std::string& id, bool saved);
    std::wstring HandleCategory(const ui::DockCategoryCommand& command);
    bool SaveCategories(dock::Preferences next, dock::Change change);
    bool SetMembership(const std::string& path, const std::string& id, bool include);
    void MembershipMenu(HWND owner, POINT point, const std::string& path);
    std::string ExistingApp(const dock::Item& item);
    UINT AppsCommand(const dock::Item& item);
    bool RunAppsCommand(UINT command, const dock::Item& item, HWND owner, POINT point);
    bool AddDockApp(const dock::Item& item, POINT screen, bool toIcon);
    void ShowApp(const std::string& path);
    void Place(std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition);
    bool DropPaths(const std::vector<std::string>& paths, std::size_t slot);
    void Arrange(std::vector<std::string> order);
    void AddMenu(POINT point);
    std::optional<std::wstring> HandlePage(ui::PageCommand command);
};
}  // namespace lume::shell
