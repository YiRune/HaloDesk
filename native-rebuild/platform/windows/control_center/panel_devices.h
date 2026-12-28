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
struct BrightnessDisplay {
    HMONITOR monitor = nullptr;
    std::wstring name;
    bool internal = false;
};
// Metadata only. Never open the physical monitor while building the picker.
std::vector<BrightnessDisplay> BrightnessDisplays(HMONITOR preferred);
// One in-flight I/O per display. Keep the last drag target while DDC/CI is busy.
struct DisplayLevel {
    std::optional<int> value, pending;
    ULONGLONG checked = 0;
    bool busy = false;
    bool Due(ULONGLONG now) const {
        return !busy && (!checked || now - checked >= (value ? 30000u : 5000u));
    }
    void Request(int next) { pending = value = next; }
    std::optional<int> Begin() {
        busy = true;
        const auto next = pending;
        pending.reset();
        return next;
    }
    void Finish(std::optional<int> result, ULONGLONG now) {
        busy = false;
        checked = now;
        if (!result) pending.reset(); // Binding invalidated. Require a fresh read before a write.
        if (!pending) value = result;
    }
};
// All calls run in the panel's background MTA, including DDC/CI and UIA.
void ReadAudioDevices(Devices& devices, bool mixer);
bool SetChannelVolume(const std::wstring& id, int value);
bool SetChannelMute(const std::wstring& id, bool mute);
void ReadRadios(Devices& devices);
bool SetRadio(RadioKind kind, bool enabled);
std::optional<int> ScreenBrightness(HMONITOR monitor, std::optional<int> set = {});
}  // namespace lume::platform::windows::control_center
