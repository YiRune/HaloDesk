#pragma once
#include "platform/windows/control_center/panel_devices.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/windows_theme.h"
#include <algorithm>
#include <array>
#include <cstddef>

namespace lume::platform::windows::control_center {
enum class Command {
    Empty, Wifi, NetworkPage, Bluetooth, BluetoothPage, Mute, SoundPage, Power,
    Brightness, Volume, Mixer, Channel, Quiet, Focus, Screenshot, Night, Cast,
    Accessibility, Picker, SessionMenu, Tray, Lock, Settings,
    Back, WifiSettings, BluetoothSettings, AudioSettings, PowerSettings,
    Privacy, Network, Output, Mode, Plan, ChannelMute, Appearance,
    TilePage, RetryBrightness, Connect, CancelConnect, Pair, Airplane, Hotspot,
    Vpn, EnergySaver, Nearby, Captions, Project, Rotation, Option, Microphone,
    RefreshUsage, LaunchApp, StartSearch, ClearSearch, StartPin, OpenCategory, CloseCategory
};
enum class Page { Main, Wifi, Bluetooth, Sound, Power, Background, Vpn, Access, Project, Usage, Start };
struct Target {
    Command command = Command::Empty;
    std::uint32_t index = 0;
    bool IsSlider() const {
        return command == Command::Volume || command == Command::Brightness || command == Command::Channel;
    }
    bool operator==(Target b) const { return command == b.command && index == b.index; }
};
struct Spot {
    Target target;
    WidgetRect bounds;
    int value = 0;
    std::uint32_t place = 0;
    int Percentage(float x) const;
};
struct DetailOption {
    std::wstring label;
    std::optional<bool> enabled;
};
struct UsageLine {
    std::wstring title, reset;
    int used;
};
struct UsageSummary {
    std::shared_ptr<const std::vector<UsageLine>> lines;
    std::array<int, 3> rings{{-1, -1, -1}};
    int used = -1;
    bool refreshing = false, cliUnavailable = false;
};
struct StartTile {
    std::wstring name;
    std::shared_ptr<const WidgetBitmap> image;
    bool header = false, pinned = false;
    std::size_t app = 0;
};
struct PanelView {
    UsageSummary usage;
    std::wstring search, category;
    std::vector<StartTile> start;
    bool synced = false;
    float PanelWidth() const { return page == Page::Start ? 640.f : Width; }
    DockSystemTrayStatus status;
    DockStatusLayout layout;
    bool quiet = false, focus = false, mixer = false, reading = false;
    Page page = Page::Main;
    std::wstring networkName;
    unsigned tilePage = 0;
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
    static constexpr std::size_t Columns = 8;
    float Height() const;
    std::vector<Spot> spots;
    const Spot* Find(Target target) const;
    Target Hit(float x, float y) const;
    std::uint32_t Place(Target target) const;
};

struct PanelGeometry {
    WidgetRect capsule, panel; // Relative to the fixed composition host, in DIPs.
    float width, height, scale, ax, ay;
    std::uint32_t reduced;
};
enum class Feedback : unsigned { Hover, Press, Release, Focus, Scroll };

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
    void Input(Feedback op, std::uint32_t place = 0, float x = 0, float y = 0);
    int Tick(WidgetRect& bounds);
    Target Hit(float& x, float& y) const;
private:
    void* host_ = nullptr;
};
}  // namespace lume::platform::windows::control_center
