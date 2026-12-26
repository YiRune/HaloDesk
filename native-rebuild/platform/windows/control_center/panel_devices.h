#pragma once
#include "platform/windows/control_center/tray_catalog.h"
#include "platform/windows/control_center/panel_outputs.h"
#include "platform/windows/control_center/panel_power.h"
#include "platform/windows/control_center/panel_wireless.h"
#include <optional>

namespace lume::platform::windows::control_center {
struct AudioChannel {
    std::wstring id, title;
    int volume = 0;
    bool muted = false;
};
struct Devices {
    std::wstring output;
    std::optional<bool> bluetooth, wifi;
    std::optional<int> brightness;
    std::vector<AudioChannel> mixer;
    std::vector<TrayItem> tray;
    std::vector<AudioOutput> outputs;
    std::vector<PairedDevice> paired;
    PowerOptions power;
    WifiList wireless;
};
enum class RadioKind { Wifi, Bluetooth };
// All calls run in the panel's background MTA, including DDC/CI and UIA.
void ReadAudioDevices(Devices& devices);
bool SetChannelVolume(const std::wstring& id, int value);
bool SetChannelMute(const std::wstring& id, bool mute);
void ReadRadios(Devices& devices);
bool SetRadio(RadioKind kind, bool enabled);
std::optional<int> ScreenBrightness(HMONITOR monitor, std::optional<int> set = {});
}  // namespace lume::platform::windows::control_center
