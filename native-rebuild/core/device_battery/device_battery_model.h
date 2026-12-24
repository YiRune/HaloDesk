#pragma once
#include "core/settings/file_store.h"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace lume::device_battery {

enum class DeviceKind {
    Laptop,
    Mouse,
    Headset,
    Keyboard,
    Gamepad,
    Phone,
    Microphone,
    Speaker,
    Other,
};

std::string_view DeviceKindId(DeviceKind kind) noexcept;

struct SubBattery {
    std::wstring name;
    int percent = -1;
    bool charging = false;
    bool full = false;
};

struct RawDeviceReading {
    std::wstring key;
    std::wstring name;
    std::wstring via;
    DeviceKind kind = DeviceKind::Other;
    int percent = -1;
    std::wstring detail;
    std::wstring levelText;
    bool charging = false;
    bool full = false;
    bool asleep = false;
    bool connected = true;
    int millivolts = 0;
    int graceSec = 0;
    bool isSystemBattery = false;
    bool unsupported = false;
    std::uint32_t brandColor = 0;
    std::vector<SubBattery> subBatteries;
};

struct DeviceReading {
    std::wstring key;
    std::string keyUtf8;
    std::wstring originalName;
    std::wstring displayName;
    std::wstring via;
    DeviceKind kind = DeviceKind::Other;
    int percent = -1;
    std::wstring detail;
    std::wstring levelText;
    bool charging = false;
    bool full = false;
    bool asleep = false;
    bool connected = true;
    int millivolts = 0;
    bool isSystemBattery = false;
    bool hidden = false;
    bool unsupported = false;
    std::uint32_t brandColor = 0;
    std::vector<SubBattery> subBatteries;
    std::uint64_t lastFreshTick = 0;
};

struct Snapshot {
    // Filtered, aliased, sorted list ready for widgets, island, and control center.
    std::vector<DeviceReading> devices;
    // All discovered non-unsupported devices (including hidden ones) for Settings management.
    std::vector<DeviceReading> allDiscovered;
    std::uint64_t updatedTick = 0;
    std::uint64_t revision = 0;
    bool polling = false;
    bool initialPollDone = false;
};

inline constexpr int kWidgetStyles = 3;
inline constexpr int kMinPollSeconds = 30;
inline constexpr int kMaxPollSeconds = 300;
inline constexpr std::size_t kMaxAliasCodePoints = 64;

struct Preferences {
    int style = 1;                  // 1: detailed list, 2: Apple ring grid, 3: compact strip
    int pollIntervalSeconds = 60;   // 30, 60, 120, 300
    bool includeSystemBattery = true;
    bool showSleeping = true;
    bool showDisconnected = false;
    bool brandColors = false;
    bool autoDetectUnknown = false;
    bool pauseOnFullscreen = false;
    bool pauseOnMaximized = false;
    std::map<std::string, std::string> aliases;
    std::set<std::string> hiddenKeys;
};

bool operator==(const Preferences& a, const Preferences& b);
inline bool operator!=(const Preferences& a, const Preferences& b) { return !(a == b); }

Preferences LoadPreferences(settings::IFileStore& files, const std::string& path);
bool SavePreferences(settings::IFileStore& files, const std::string& path, const Preferences& prefs);

std::string WideToUtf8(std::wstring_view text);
std::wstring Utf8ToWide(std::string_view text);
std::string SanitizeAlias(std::string_view raw);

struct AlertOptions {
    bool lowEnabled = true;
    int lowThreshold = 20;      // 5..40
    bool tieredAlerts = true;   // 10% and 5% follow-up warnings
    bool fullEnabled = true;
    bool connectEnabled = true;
};

enum class AlertKind {
    Low,
    Critical,
    Emergency,
    FullCharged,
    Connected,
};

struct BatteryEvent {
    AlertKind kind = AlertKind::Low;
    std::wstring key;
    std::wstring name;
    DeviceKind deviceKind = DeviceKind::Other;
    int percent = -1;
    bool charging = false;
    std::wstring detail;
    std::wstring via;
    std::uint32_t brandColor = 0;
};

struct PollUpdate {
    Snapshot snapshot;
    std::vector<BatteryEvent> events;
};

// Pure state machine that merges raw polls, preserves last known readings during
// sleep/grace periods, applies user preferences (aliases, hidden keys, filters),
// and computes low-battery, full-charge, and connect-popup events without spam.
class DeviceBatteryTracker final {
public:
    PollUpdate Ingest(const std::vector<RawDeviceReading>& raw,
                      const Preferences& prefs,
                      const AlertOptions& alerts,
                      std::uint64_t nowMs);

    // Re-applies preferences (rename, hide/show, filter toggles) without polling hardware.
    Snapshot ReapplyPreferences(const Preferences& prefs, bool polling = false) const;

private:
    struct DeviceMemory {
        RawDeviceReading lastRaw;
        int lastPercent = -1;
        int lastAlertPercent = -1;
        std::uint64_t lastFreshTick = 0;
        std::uint64_t lastSeenTick = 0;
        std::uint64_t lastConnectEventTick = 0;
        unsigned consecutiveMisses = 0;
        bool currentlyConnected = false;
        bool connectPopupPending = false;
        bool lowWarned = false;
        bool criticalWarned = false;
        bool emergencyWarned = false;
        bool fullWarned = false;
        bool sawChargingNotFull = false;
    };

    Snapshot BuildSnapshot(const Preferences& prefs, std::uint64_t updatedTick, bool polling) const;

    std::map<std::wstring, DeviceMemory> memory_;
    std::vector<RawDeviceReading> lastMerged_;
    std::uint64_t lastUpdatedTick_ = 0;
    std::uint64_t revision_ = 0;
    bool baselineDone_ = false;
};

// Returns the best-matching wireless device reading for a Bluetooth device name
// shown in the Control Center Bluetooth list.
std::optional<DeviceReading> MatchBluetoothReading(const Snapshot& snapshot, std::wstring_view bluetoothName);

// Progress bars/rings are hidden while a device is actively charging (before full).
constexpr bool ShouldShowBatteryProgress(const DeviceReading& device) noexcept {
    return !(device.connected && device.charging && !device.full);
}

// Wireless peripheral charging percentages are often inaccurate/frozen until full;
// show "Charging" instead of a numeric percentage until full, while keeping laptop ACPI %.
constexpr bool ShouldShowBatteryPercent(const DeviceReading& device) noexcept {
    return !(!device.isSystemBattery && device.connected && device.charging && !device.full);
}

// Filters snapshot devices to external wireless peripherals only (excluding laptop battery).
std::vector<DeviceReading> ExternalWirelessDevices(const Snapshot& snapshot);

}  // namespace lume::device_battery
