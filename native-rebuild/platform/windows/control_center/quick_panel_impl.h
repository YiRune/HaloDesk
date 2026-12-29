// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#pragma once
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
namespace quick_panel_internal {
inline constexpr UINT Frame = WM_APP + 0x71a, Results = WM_APP + 0x71b, TrayChanged = WM_APP + 0x71c;
inline constexpr UINT DisplayResults = WM_APP + 0x71d;
inline constexpr auto ClassName = lume::window_ids::QuickPanelClass;
inline constexpr UINT_PTR RefreshWifi = 0x287, Settle = 0x288, TrayRefresh = 0x289, TrayScroll = 0x28a;
inline constexpr UINT_PTR TrayMenu = 0x28b, TrayTip = 0x28c;
inline constexpr UINT_PTR TrayInventory = 0x28d;
inline constexpr UINT_PTR StartFileSearch = 0x28e, ShellMenuGuard = 0x28f;
inline constexpr UINT_PTR TrayHoverWatch = 0x290;
inline constexpr UINT_PTR SliderFeedback = 0x291, TrayClickExpiry = 0x292;
inline constexpr UINT_PTR TrayLaunchWatch = 0x293;
inline constexpr UINT_PTR TrayPrograms = 0x294;
inline constexpr UINT_PTR UsageCountdown = 0x295;
inline constexpr UINT UsageCountdownMs = 30000;
inline constexpr UINT TrayTipDelayMs = 150, TrayTipSwitchMs = 65, TrayNativeDwellMs = 45;
inline constexpr ULONGLONG TrayCrossingGraceMs = 160;
inline constexpr ULONGLONG TrayRetiringTtlMs = 5000;
inline constexpr UINT_PTR TileHover = 0x29e;
inline constexpr float Margin = 8.f;
using Cmd = Command;

struct PanelPlacement {
    PanelGeometry geometry;
    RECT destination;
    unsigned dpi;
};
std::optional<PanelPlacement> PlacePanel(const PanelAnchor& anchor, const PanelView& view,
                                         RECT screen, unsigned monitorDpi, bool reduced);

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

bool TrayOwner(HWND window, DWORD process, DWORD pid, const std::wstring& program);
// Wire order matches hd_tray_menu_step. UIA menus have no Rust callback owner.
enum class MenuStep : unsigned { KeepWaiting, TrackOwner, WaitForExit, Clear, Close, Restore };

struct TrayMenuExit {
    static constexpr UINT PollMs = 100;
    static constexpr ULONGLONG GraceMs = 1000;
    std::optional<ULONGLONG> started;

    bool Begin(ULONGLONG now) {
        if (started) return false;
        started = now;
        return true;
    }
    bool Settled(ULONGLONG now) const { return started && now - *started >= GraceMs; }
    static bool Missing(const std::vector<TrayItem>& items, std::uint64_t token) {
        return std::none_of(items.begin(), items.end(), [token](const auto& item) {
            return item.registration == token;
        });
    }
    static MenuStep Explorer(bool panel, bool settled, bool gone) {
        if (gone) return panel ? MenuStep::Clear : MenuStep::Restore;
        if (!settled) return panel ? MenuStep::KeepWaiting : MenuStep::WaitForExit;
        return panel ? MenuStep::Clear : MenuStep::Close;
    }
};

bool IsPointOnPopupSurface(HWND popup, HWND under, POINT cursor, unsigned scale,
                           bool overPanel, bool overOtherTrayIcon);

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

    bool Matches(HWND window) const;
    bool Track(HWND window);
    void Begin(const TrayItem& item, POINT at, unsigned dpiScale, const std::vector<HWND>& reusable = {});
    void FindPopup();
};

struct RetiringPreview {
    std::uint64_t token = 0;
    HWND popup = nullptr;
    DWORD popupPid = 0;
    ULONGLONG since = 0;
    std::shared_ptr<const dock_sources::TrayPreviewMatch> exclusion;
    bool hidePosted = false;

    bool Alive(ULONGLONG now) const;
    bool Owns(HWND window) const;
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

    bool Active() const;
    bool Closing() const;
    POINT CallbackPoint(POINT actual) const;
    void Enter(Phase next, ULONGLONG now);
    void PublishBroadExclusion();
    void LockExclusionToPopup();
    void Prepare(const TrayItem& item, POINT at, unsigned dpiScale, const std::vector<HWND>& reusable);
    bool TrackAndLock(HWND window);
    void FindPopupAndLock();
    bool Owns(HWND window) const;
    bool CrossingToPreview(POINT cursor, POINT origin, unsigned dpiScale) const;
};

using HoverPhase = TrayHoverSession::Phase;
}  // namespace quick_panel_internal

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
    std::shared_ptr<quick_panel_internal::WifiSecret> secret;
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
    bool embedTray = false;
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
    quick_panel_internal::TrayHoverSession flyout;
    std::vector<quick_panel_internal::RetiringPreview> retiring;
    UINT hoverInterval = 0;
    ULONGLONG trayFocusLostAt = 0;
    quick_panel_internal::TrayFlyout menuWindow;
    quick_panel_internal::TrayMenuExit menuExit;
    POINT trayPointer{};
    bool trayPending = false, trackingMenu = false, tipShown = false;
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
        bool Match(HWND next);
    } trayLaunch;
    std::uint32_t dragPlace = 0;
    float scrollStep = 0;
    POINT dragPoint{};
    using HoverPhase = quick_panel_internal::HoverPhase;

    ~Impl();
    bool Create();
    void EndInput();
    void Hide();
    void Close(bool deactivated = false);
    bool RefreshClock(const DockSnapshot& snapshot, bool initial = false);
    void SetStatus(const DockSnapshot& snapshot);
    bool Layout();
    void Resize();
    void ResetInteraction();
    bool ShowsTray() const;
    bool AllowsTrayHoverPreview() const { return view.AllowsTrayHoverPreview(); }
    bool TrayNoticesChanged(const DockSnapshot& snapshot) const;
    void EnterTray();
    void RefreshTray();
    void RefreshHoveredTip();
    void PruneRetiring(ULONGLONG now);
    bool IsRetiringWindow(HWND window) const;
    std::uint64_t DepartingRegistration(HWND window) const;
    bool DepartingPreview(HWND window) const;
    bool DepartingRim(HWND window, POINT cursor) const;
    void RetireCurrentFlyout(ULONGLONG now);
    bool WatchEvery(UINT ms);
    void UpdateHoverTimer();
    void ResetFlyout(bool clearRetiring = false);
    void StopFlyout(bool observeExit = false);
    bool AwaitExit(bool returning = false);
    void RetireQQCard(const TrayItem& next, POINT cursor, ULONGLONG now);
    void CancelTip(bool moving = false);
    const TrayItem* HoveredIcon() const;
    void TextTip();
    HWND SamplePointer(POINT& cursor) const;
    void ShowTrayTip();
    bool HandoffToFlyout(HWND next);
    void WatchFlyout();
    void EndTrayMenu();
    void CheckTrayMenu(bool timer);
    void SetTrayAnchor(const TrayItem& item, Target target, POINT* menuPoint = nullptr, quick_panel_internal::TrayHoverSession* hover = nullptr);
    void EndTrayLaunch();
    bool HandoffToLaunch(HWND next);
    void WatchTrayLaunch();
    void EndClick(bool replacing = false);
    void ExpireClick();
    void ClickTray(std::size_t index, TrayClick click, POINT point);
    void DragTray(Target hit, POINT point, float x, float y);
    void DropTray(Target hit, float x, float y);
    void ReadSound();
    void ReadPower();
    void ReadWireless();
    void LoadControls();
    void InvokeControl(Target target);
    void StopTileHover();
    void DragQuickTile(Target hit, POINT point, bool wheel = false);
    void CommitTile(unsigned slot);
    void TurnTiles(int direction);
    void SyncUsageCountdownTimer();
    void Navigate(Page page);
    void PreferDisplay();
    void ShowDisplay();
    void TransferLevel(unsigned index);
    void ReadBrightness(bool force = false);
    void ResetDisplays();
    void Fetch();
    void RefreshRadios();
    void ChangePower(Target target);
    void CancelJoin();
    void PasswordChar(wchar_t ch);
    void Join(WifiNetwork network);
    static const std::wstring& EmptyKey();
    void ChooseNetwork(Target target);
    void PairDevice(Target target);
    void SelectOutput(Target target);
    void MuteChannel(Target target);
    void ProjectStart();
    void SearchFiles();
    void ResumeResults();
    void RefreshPopup(Target focus = {});
    void DismissPopup(bool keyboard);
    void OpenMenu(Target owner, std::optional<POINT> point = {});
    void ChooseMenu(Target choice);
    void LoadStart();
    void LoadIcons();
    void LaunchApp(std::size_t slot, bool elevated = false);
    bool SearchActive() const;
    void PasteSearch();
    void CancelComposition();
    void PositionCandidates();
    bool Compose(LPARAM flags);
    void SearchChar(wchar_t ch);
    bool Toggle(PanelAnchor next, const DockSnapshot& snapshot, Action action);
    void Invalidate();
    bool Paint(bool arranged = false);
    void SettleMotion();
    void Slider(Target t, int next);
    void RefreshCalendar(bool keyboard = false);
    void InvokeClock(Target t);
    void Invoke(Target t, TrayClick click = TrayClick::Left, std::optional<POINT> point = std::nullopt);
    std::pair<float, float> Local(POINT p) const;
    void Pointer(UINT message, POINT point);
    void FocusTarget(Target t);
    void Key(WPARAM key, bool repeat);
    static LRESULT CALLBACK Procedure(HWND window, UINT msg, WPARAM w, LPARAM l);
};
}  // namespace lume::platform::windows::control_center
