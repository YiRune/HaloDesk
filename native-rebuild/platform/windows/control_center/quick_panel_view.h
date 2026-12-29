#pragma once
#include "platform/windows/control_center/clock_page.h"
#include "core/dock/dock_model.h"
#include "platform/windows/control_center/panel_devices.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/windows_theme.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>

namespace lume::platform::windows::control_center {
enum class Command {
    Empty, Wifi, NetworkPage, Bluetooth, BluetoothPage, Mute, SoundPage, Power,
    Brightness, Volume, Mixer, Channel, Quiet, Focus, Screenshot, Night, Cast,
    Accessibility, Picker, SessionMenu, Tray, Lock, Settings,
    Back, WifiSettings, BluetoothSettings, AudioSettings, PowerSettings,
    Privacy, Network, Output, Mode, Plan, ChannelMute, Appearance,
    TilePage, RetryBrightness, Connect, CancelConnect, Pair, Airplane, Hotspot,
    Vpn, EnergySaver, Nearby, Captions, Project, Rotation, Option, Microphone,
    RefreshUsage, LaunchApp, StartSearch, ClearSearch, StartPin, OpenCategory, CloseCategory, WindowsStart,
    Displays, SelectDisplay,
    DismissPopup = 70, MenuLaunch, MenuPin, SessionLock, SessionSleep, SessionSignOut, SessionRestart, SessionShutDown,
    CategoryTitle, MenuRunAsAdmin = 79, MenuDockPin, MenuOpenLocation, MenuUninstall, MenuMoreOptions,
    UpdateRestart, UpdateShutDown,
    CalendarStep = 90, CalendarZoom, CalendarToday, CalendarPick, CalendarExpand, ClockTab,
    TimeSettings, FocusMinutes, NotificationCenter, NotificationAccess, NotificationPrivacy,
    NoteOpen, NoteDismiss, NotesClear, TaskToggle, TaskEdit, TaskAdd,
    Transport, TimerStart, TimerPause, TimerEnd, ToggleUsageCard = 111, BackgroundPage = 112,
    MediaSeek = 113, MediaSource = 114
};
enum class Page { Main, Wifi, Bluetooth, Sound, Power, Background, Vpn, Access, Project, Usage, Start, Clock };
struct Target {
    Command command = Command::Empty;
    std::uint32_t index = 0;
    bool IsSlider() const {
        return command == Command::Volume || command == Command::Brightness ||
               command == Command::Channel || command == Command::MediaSeek;
    }
    bool operator==(Target b) const { return command == b.command && index == b.index; }
};
struct Spot {
    Target target;
    WidgetRect bounds;
    int value = 0;
    std::uint32_t place = 0;
    int Percentage(float x) const;
    RECT ScreenRect(const RECT& panel, unsigned dpi) const;
};
struct SliderWheel {
    Target last;
    int remainder = 0;
    int Steps(Target target, int delta) {
        if (!(target == last) || (delta < 0) != (remainder < 0)) remainder = 0;
        last = target;
        remainder += delta;
        const int steps = remainder / WHEEL_DELTA;
        remainder %= WHEEL_DELTA;
        return steps;
    }
};
struct TrayClickGuard {
    std::uint64_t token = 0;
    ULONGLONG until = 0;
    bool lostFocus = false;
    bool Waiting(ULONGLONG now) const { return token && now < until; }
    bool Second(std::uint64_t id, ULONGLONG now) const { return id == token && Waiting(now); }
};
struct DetailOption {
    std::wstring label;
    std::optional<bool> enabled;
};
struct UsageLine {
    std::wstring title, reset;
    int used;
};
struct UsageMetric {
    std::wstring label;    // e.g. L"5小时", L"7天", or detail L"Gemini · 5小时"
    std::wstring reset;    // Countdown e.g. L"4小时12分后重置", L"已重置", L"未消耗"
    int used = 0;          // 0..100
    bool expired = false;
    bool operator==(const UsageMetric& o) const {
        return label == o.label && reset == o.reset && used == o.used && expired == o.expired;
    }
};
struct UsageCard {
    std::wstring id;       // Stable key for expand/collapse persistence
    std::wstring title;    // e.g. L"反重力 · trullmargeret" or L"Codex"
    bool activeAccount = true;
    bool multiAccount = false;
    int peakUsed = 0;      // Worst used % for card summary color
    std::vector<UsageMetric> summary; // 1-2 compact summary bars (5h / 7d)
    std::vector<UsageMetric> details; // Optional expandable per-model breakdown rows
    bool operator==(const UsageCard& o) const {
        return id == o.id && title == o.title && activeAccount == o.activeAccount &&
               multiAccount == o.multiAccount && peakUsed == o.peakUsed &&
               summary == o.summary && details == o.details;
    }
};
struct UsageSummary {
    std::shared_ptr<const std::vector<UsageLine>> lines;
    std::shared_ptr<const std::vector<UsageCard>> cards;
    std::array<int, 3> rings{{-1, -1, -1}};
    int used = -1;
    bool refreshing = false, cliUnavailable = false;
};
namespace AppMenuFlags {
constexpr unsigned RunAsAdmin = 1u << 0;
constexpr unsigned DockPin = 1u << 1;
constexpr unsigned DockPinned = 1u << 2;
constexpr unsigned OpenLocation = 1u << 3;
constexpr unsigned Uninstall = 1u << 4;
constexpr unsigned MoreOptions = 1u << 5;
constexpr unsigned IsFile = 1u << 6;
}  // namespace AppMenuFlags

struct StartTile {
    std::wstring name;
    std::shared_ptr<const WidgetBitmap> image;
    bool header = false, pinned = false;
    std::size_t app = 0;
    unsigned menuFlags = 0;
    bool isFile = false;
};
struct PanelMenu {
    Target owner;
    unsigned x = 0, y = 0; // Panel DIPs. No HWND or screen coordinates cross the bridge.
    std::wstring appId;
    bool pinned = false;
    bool Open() const { return owner.command != Command::Empty; }
};
struct PanelView {
    ClockPage clock;
    UsageSummary usage;
    std::vector<std::wstring> expandedUsageCards;
    std::wstring search, category;
    unsigned fileReads = 0;
    // Uncommitted IME input is displayed separately and never sent to the app index.
    std::wstring preedit;
    unsigned preeditCursor = 0;
    std::vector<StartTile> start;
    PanelMenu menu;
    bool HasPopup() const { return menu.Open() || !category.empty(); }
    bool synced = false;
    bool updatePending = false;
    std::wstring traySummary;
    float PanelWidth() const;
    DockSystemTrayStatus status;
    DockStatusLayout layout;
    bool quiet = false, focus = false, mixer = false, reading = false;
    bool displays = false;
    bool embedTray = false;
    bool backgroundFromMain = false;
    static constexpr std::size_t EmbedTrayCols = 8;
    static constexpr unsigned EmbedTrayMaxRows = 2;
    unsigned embedTrayRow = 0;
    int embedTrayDrag = -1;
    unsigned EmbedTrayMaxRow() const;
    bool ScrollEmbedTray(int wheelDelta);
    bool InEmbedTray(float x, float y, Target hit = {}) const;
    bool AllowsTrayHoverPreview() const { return page == Page::Background; }
    bool ShowingTiles() const { return page == Page::Main && !mixer && !displays; }
    std::vector<std::wstring> displayNames;
    unsigned displayIndex = 0;
    Command adjusting = Command::Empty;
    SliderWheel sliderWheel;
    Page page = Page::Main;
    std::wstring networkName;
    unsigned tilePage = 0;
    static constexpr unsigned TilesPerPage = 8, NoTile = 16;
    static constexpr std::array<Command, NoTile> DefaultTiles{
        Command::Quiet, Command::Focus, Command::Appearance, Command::Screenshot, Command::Picker, Command::Night,
        Command::Cast, Command::Accessibility, Command::Airplane, Command::Hotspot, Command::Vpn, Command::EnergySaver,
        Command::Nearby, Command::Captions, Command::Project, Command::Rotation};
    using VisibleTiles = std::array<Command, TilesPerPage>;
    std::array<Command, NoTile> tileOrder = DefaultTiles;
    unsigned tileFrom = NoTile, tileTo = NoTile;
    void RestoreTiles(const std::vector<std::string>& ids);
    VisibleTiles CurrentTiles() const;
    unsigned TileSlot(Target t) const;
    bool MovingTile() const { return tileFrom != NoTile; }
    void CancelTile() { tileFrom = tileTo = NoTile; }
    bool DropTile(unsigned slot, const std::function<bool(const std::vector<std::string>&)>& save);
    bool readingBrightness = true;
    std::optional<unsigned> passwordLength;
    std::vector<DetailOption> options;
    static constexpr std::array<Command, 7> Toggles{Command::Airplane, Command::Hotspot,
        Command::EnergySaver, Command::Nearby, Command::Rotation, Command::Night, Command::Microphone};
    std::array<std::optional<bool>, Toggles.size()> toggles{};
    bool InTiles(float x, float y) const;
    bool ChangeTiles(int direction);
    int tileWheel = 0;
    WindowsThemeColors theme;
    Devices devices;
    float scroll = 0, scrollLimit = 0;
    WidgetRect body{};
    Target hovered, pressed;
    std::wstring message;
    static constexpr float Width = 384.f;
    float Height() const;
    std::vector<Spot> spots;
    const Spot* Find(Target target) const;
    bool MenuDivider(float x, float y) const;
    Target Hit(float x, float y) const;
    Target CategoryFocus(Target from, WPARAM key, bool shift) const;
    std::uint32_t Place(Target target) const;
};

struct PanelGeometry {
    WidgetRect capsule, panel; // Relative to the fixed composition host, in DIPs.
    float width, height, scale, ax, ay;
    std::uint32_t reduced;
    std::uint32_t bounce = 1;
};
enum class Feedback : unsigned { Hover, Press, Release, Focus, Scroll, TrayDrag = 5, FocusApp = 6, EmbedScroll = 7 };

// Thread-affine owner of Smooth's compositor target. No Rust type escapes the ABI.
class SmoothSurface final {
public:
    SmoothSurface() = default;
    ~SmoothSurface();
    SmoothSurface(const SmoothSurface&) = delete;
    SmoothSurface& operator=(const SmoothSurface&) = delete;
    bool Attach(HWND window);
    std::shared_ptr<const WidgetBitmap> StatusImage(const PanelView& view);
    void Reset();
    void Detach();
    bool Present(PanelView& view, const PanelGeometry& geometry, bool closing = false);
    bool Scroll(PanelView& view, float delta);
    bool ScrollEmbedded(PanelView& view);
    bool Focus(PanelView& view, Target target);
    void Input(Feedback op, std::uint32_t place = 0, float x = 0, float y = 0);
    bool ShowTip(const PanelView& view, Target target);
    int Tick(WidgetRect& bounds);
    Target Hit(float& x, float& y) const;
private:
    void* host_ = nullptr;
};
}  // namespace lume::platform::windows::control_center
