#pragma once
#include "platform/windows/control_center/panel_devices.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/windows_theme.h"
#include <algorithm>
#include <cstddef>

namespace lume::platform::windows::control_center {
enum class Command {
    Empty, Wifi, NetworkPage, Bluetooth, BluetoothPage, Mute, SoundPage, Power,
    Brightness, Volume, Mixer, Channel, Quiet, StayAwake, Display, Night, Cast,
    Accessibility, Keyboard, WindowsPanel, Tray, Overflow, Lock, Settings,
    WindowsSettings, Back, TrayPage, WifiSettings, BluetoothSettings, AudioSettings, PowerSettings,
    Privacy, Network, Output, Mode, Plan, ChannelMute, Refresh, Appearance
};
enum class Page { Main, Wifi, Bluetooth, Sound, Power, Tray };
struct Target {
    Command command = Command::Empty;
    std::size_t index = 0;
    bool IsSlider() const {
        return command == Command::Volume || command == Command::Brightness || command == Command::Channel;
    }
    bool operator==(Target b) const { return command == b.command && index == b.index; }
};
struct Spot {
    Target target;
    WidgetRect bounds;
    int value = 0;
    int Percentage(float x) const;
};
struct PanelView {
    DockSystemTrayStatus status;
    bool quiet = false, awake = false, mixer = false, loading = true, reading = false;
    Page page = Page::Main;
    std::wstring networkName;
    WindowsThemeColors theme;
    Devices devices;
    float scroll = 0, scrollLimit = 0;
    WidgetRect body{};
    Target hovered, pressed;
    float press = 1.f, clickX = 0.f, clickY = 0.f, flash = 1.f;
    Target flashing;
    std::wstring message;
    static constexpr float Width = 384.f;
    static constexpr std::size_t Columns = 8;
    bool Scroll(float delta);
    float Height() const;
    std::vector<Spot> spots;
    const Spot* Find(Target target) const;
    Target Hit(float x, float y) const;
    void Draw(WidgetCanvas& canvas, float alpha);
};
}  // namespace lume::platform::windows::control_center
