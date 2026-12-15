#include "apps/shell/device_battery_session.h"
#include "apps/shell/widget_session_common.h"
#include "core/widget/widget_preferences_store.h"
#include "platform/windows/device_battery/device_battery_view.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/display_layout_memory.h"
#include "platform/windows/widget_ui/native_widget_window.h"
#include "vendor/nlohmann/json.hpp"
#include <atomic>
#include <utility>

namespace lume::shell {
using namespace platform::windows;
namespace {

constexpr widget::Limits kLimits{360, 220, 160, 64, 720, 720};
constexpr std::size_t kMaxCommandCharacters = 2048;

widget::Preferences FittedForStyle(widget::Preferences value, int style) {
    const auto bounds = DefaultBoundsForBatteryStyle(style);
    value.width = bounds.width;
    value.height = bounds.height;
    return value;
}

std::wstring WideAscii(const nlohmann::json& j) {
    const auto encoded = j.dump(-1, ' ', true);
    return {encoded.begin(), encoded.end()};
}

nlohmann::json EncodeDevice(const device_battery::DeviceReading& d) {
    nlohmann::json subs = nlohmann::json::array();
    for (const auto& sub : d.subBatteries) {
        subs.push_back({
            {"name", device_battery::WideToUtf8(sub.name)},
            {"percent", sub.percent},
            {"charging", sub.charging},
            {"full", sub.full},
        });
    }
    return {
        {"key", d.keyUtf8},
        {"originalName", device_battery::WideToUtf8(d.originalName)},
        {"name", device_battery::WideToUtf8(d.displayName)},
        {"via", device_battery::WideToUtf8(d.via)},
        {"kind", std::string(device_battery::DeviceKindId(d.kind))},
        {"percent", d.percent},
        {"detail", device_battery::WideToUtf8(d.detail)},
        {"levelText", device_battery::WideToUtf8(d.levelText)},
        {"charging", d.charging},
        {"full", d.full},
        {"asleep", d.asleep},
        {"connected", d.connected},
        {"isSystemBattery", d.isSystemBattery},
        {"hidden", d.hidden},
        {"brandColor", d.brandColor},
        {"subBatteries", std::move(subs)},
    };
}

}  // namespace

struct DeviceBatterySession::Impl {
    Impl(HINSTANCE inst,
         std::string widgetPath,
         std::shared_ptr<WirelessBatteryService> svc,
         Notify cb,
         std::function<void()> settings,
         settings::IFileStore* externalFiles)
        : path(std::move(widgetPath)),
          service(std::move(svc)),
          notify(std::move(cb)),
          openSettings(std::move(settings)),
          store(externalFiles ? *externalFiles : localFiles, kLimits),
          loaded(store.Load(this->path)),
          prefs(loaded.value),
          window(inst, L"HaloDesk 设备电量", kLimits, Ports()) {
        if (service) {
            subscriptionToken = service->SubscribeSnapshots([this](auto) {
                const HWND hwnd = target.load();
                if (hwnd && !pending.exchange(true) &&
                    !PostMessageW(hwnd, NativeWidgetWindow::UpdateMessage, 0, 0)) {
                    pending = false;
                }
            });
        }
    }

    ~Impl() { Shutdown(); }

    WidgetWindowPorts Ports() {
        WidgetWindowPorts ports{
            [this](WidgetCanvas& c, float w, float h) {
                const auto snap = service ? service->Latest() : std::make_shared<const device_battery::Snapshot>();
                const auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
                DrawDeviceBatteryWidget(c, w, h, *snap, {dp.style, dp.brandColors, english}, 1.f);
            },
            [this](WidgetAction action, const auto& bounds) { HandleNative(action, bounds); },
            [this] { RepaintFromService(); },
            [this] { if (!stopped && !applying && notify) notify(State(), false); }
        };
        ports.glassScope = glass_scope::DeviceBattery;
        ports.layoutKey = MakeWidgetLayoutKey("device-battery", path);
        ports.menu = [this](HWND owner, POINT point, const widget::Preferences& appearance) {
            const auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
            const std::vector<LumeWidgetMenu::PanelEntry> actions{
                {english ? L"Refresh now" : L"立即刷新", LumeWidgetMenu::PanelIcon::Refresh},
            };
            const std::vector<std::wstring> styles{
                english ? L"Style 1 · Detailed list" : L"样式一 · 详细列表",
                english ? L"Style 2 · Ring grid" : L"样式二 · 环形网格",
                english ? L"Style 3 · Compact strip" : L"样式三 · 紧凑横条",
            };
            return LumeWidgetMenu::ShowPanel(
                owner, point, actions,
                english ? L"Battery style" : L"电量样式",
                styles, dp.style,
                appearance.frosted, appearance.locked, nullptr,
                appearance.transparent, true, appearance.acrylic);
        };
        ports.command = [this](UINT command, const widget::Preferences&) { HandleMenuCommand(command); };
        return ports;
    }

    std::wstring State(bool applied = false, bool saved = false) const {
        const auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
        const auto snap = service ? service->Latest() : std::make_shared<const device_battery::Snapshot>();
        nlohmann::json devices = nlohmann::json::array();
        for (const auto& d : snap->allDiscovered) {
            devices.push_back(EncodeDevice(d));
        }
        const nlohmann::json doc{
            {"version", 1},
            {"type", "deviceBattery-state"},
            {"enabled", prefs.enabled},
            {"running", Running()},
            {"locked", prefs.locked},
            {"material", prefs.transparent ? "none" : prefs.acrylic ? "acrylic" : prefs.frosted ? "frosted-glass" : "liquid-glass"},
            {"materialStatus", widget_session::MaterialStatusName(window.MaterialState())},
            {"loadStatus", widget_session::LoadStatusName(loaded.state)},
            {"error", device_battery::WideToUtf8(error)},
            {"width", prefs.width},
            {"height", prefs.height},
            {"result", applied ? "applied" : "snapshot"},
            {"saved", saved},
            {"style", std::to_string(dp.style)},
            {"pollInterval", dp.pollIntervalSeconds},
            {"includeSystemBattery", dp.includeSystemBattery},
            {"showSleeping", dp.showSleeping},
            {"showDisconnected", dp.showDisconnected},
            {"brandColors", dp.brandColors},
            {"autoDetectUnknown", dp.autoDetectUnknown},
            {"pauseOnFullscreen", dp.pauseOnFullscreen},
            {"pauseOnMaximized", dp.pauseOnMaximized},
            {"initialPollDone", snap->initialPollDone},
            {"devices", std::move(devices)},
        };
        return WideAscii(doc);
    }

    bool Running() const { return window.Handle() != nullptr; }

    void StopRuntime() {
        target = nullptr;
        pending = false;
        const HWND hwnd = window.Handle();
        MSG msg{};
        if (hwnd) {
            while (PeekMessageW(&msg, hwnd, NativeWidgetWindow::UpdateMessage, NativeWidgetWindow::UpdateMessage, PM_REMOVE)) {}
        }
        window.Stop();
    }

    bool Runtime(const widget::Preferences& value) {
        if (!value.enabled) {
            StopRuntime();
            return window.Configure(value);
        }
        if (!window.Configure(value) || !window.Start()) return false;
        target = window.Handle();
        if (service) service->RefreshNow(50);
        return true;
    }

    bool Restore() {
        if (stopped) return false;
        applying = true;
        const bool ok = Runtime(prefs);
        applying = false;
        if (ok && prefs.enabled && window.Handle()) {
            const auto bounds = widget::Clamped(window.PreferredBounds(), kLimits);
            prefs.x = bounds.x;
            prefs.y = bounds.y;
            prefs.placed = bounds.placed;
            prefs.width = bounds.width;
            prefs.height = bounds.height;
        }
        if (!ok) {
            const bool layer = window.PlacementFailed();
            StopRuntime();
            error = layer ? L"layer" : L"runtime";
        }
        return ok;
    }

    bool ApplyWindow(widget::Preferences next) {
        if (stopped || applying) return false;
        applying = true;
        const auto previous = prefs;
        if (!Runtime(next)) {
            const bool layer = window.PlacementFailed();
            Runtime(previous);
            error = layer ? L"layer" : L"runtime";
            applying = false;
            return false;
        }
        if (next.enabled) {
            const auto bounds = widget::Clamped(window.PreferredBounds(), kLimits);
            next.x = bounds.x;
            next.y = bounds.y;
            next.placed = bounds.placed;
            next.width = bounds.width;
            next.height = bounds.height;
        }
        if (!store.Save(path, next)) {
            const bool rollback = Runtime(previous);
            error = rollback ? L"save" : L"rollback";
            applying = false;
            return false;
        }
        prefs = next;
        loaded.state = widget::LoadState::Loaded;
        error.clear();
        applying = false;
        return true;
    }

    bool ApplyDataPrefs(const device_battery::Preferences& next, bool refitBounds = false) {
        if (!service) return false;
        const auto prev = service->GetPreferences();
        if (!service->UpdatePreferences(next)) {
            error = L"save";
            return false;
        }
        error.clear();
        if (refitBounds && prev.style != next.style) {
            ApplyWindow(FittedForStyle(prefs, next.style));
        } else if (window.Handle()) {
            window.Paint();
        }
        return true;
    }

    std::optional<std::wstring> HandlePage(ui::PageCommand command) {
        if (stopped || applying) return {};
        if (command == ui::PageCommand::Ready) return State();
        if (command == ui::PageCommand::DeviceBatteryRefresh) {
            if (service) service->RefreshNow(0);
            return State();
        }
        if (command == ui::PageCommand::DeviceBatteryStyle1 ||
            command == ui::PageCommand::DeviceBatteryStyle2 ||
            command == ui::PageCommand::DeviceBatteryStyle3) {
            auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
            dp.style = command == ui::PageCommand::DeviceBatteryStyle1 ? 1
                     : command == ui::PageCommand::DeviceBatteryStyle2 ? 2 : 3;
            const bool saved = ApplyDataPrefs(dp, true);
            return State(true, saved);
        }
        if (command >= ui::PageCommand::DeviceBatteryScaleFirst &&
            command <= ui::PageCommand::DeviceBatteryScaleLast) {
            const int percent = widget::MinScalePercent +
                static_cast<int>(command) - static_cast<int>(ui::PageCommand::DeviceBatteryScaleFirst);
            const auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
            const int defaultW = DefaultBoundsForBatteryStyle(dp.style).width;
            const auto next = widget::Scaled(prefs, percent, defaultW, kLimits);
            const bool saved = ApplyWindow(next);
            return State(true, saved);
        }
        if (command == ui::PageCommand::DeviceBatteryPoll30 ||
            command == ui::PageCommand::DeviceBatteryPoll60 ||
            command == ui::PageCommand::DeviceBatteryPoll120 ||
            command == ui::PageCommand::DeviceBatteryPoll300) {
            auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
            dp.pollIntervalSeconds = command == ui::PageCommand::DeviceBatteryPoll30 ? 30
                                   : command == ui::PageCommand::DeviceBatteryPoll60 ? 60
                                   : command == ui::PageCommand::DeviceBatteryPoll120 ? 120 : 300;
            const bool saved = ApplyDataPrefs(dp);
            return State(true, saved);
        }
        if (command == ui::PageCommand::DeviceBatteryIncludeSystemOn ||
            command == ui::PageCommand::DeviceBatteryIncludeSystemOff ||
            command == ui::PageCommand::DeviceBatteryShowSleepingOn ||
            command == ui::PageCommand::DeviceBatteryShowSleepingOff ||
            command == ui::PageCommand::DeviceBatteryShowDisconnectedOn ||
            command == ui::PageCommand::DeviceBatteryShowDisconnectedOff ||
            command == ui::PageCommand::DeviceBatteryBrandColorsOn ||
            command == ui::PageCommand::DeviceBatteryBrandColorsOff ||
            command == ui::PageCommand::DeviceBatteryAutoDetectOn ||
            command == ui::PageCommand::DeviceBatteryAutoDetectOff ||
            command == ui::PageCommand::DeviceBatteryPauseFullscreenOn ||
            command == ui::PageCommand::DeviceBatteryPauseFullscreenOff ||
            command == ui::PageCommand::DeviceBatteryPauseMaximizedOn ||
            command == ui::PageCommand::DeviceBatteryPauseMaximizedOff) {
            auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
            switch (command) {
                case ui::PageCommand::DeviceBatteryIncludeSystemOn: dp.includeSystemBattery = true; break;
                case ui::PageCommand::DeviceBatteryIncludeSystemOff: dp.includeSystemBattery = false; break;
                case ui::PageCommand::DeviceBatteryShowSleepingOn: dp.showSleeping = true; break;
                case ui::PageCommand::DeviceBatteryShowSleepingOff: dp.showSleeping = false; break;
                case ui::PageCommand::DeviceBatteryShowDisconnectedOn: dp.showDisconnected = true; break;
                case ui::PageCommand::DeviceBatteryShowDisconnectedOff: dp.showDisconnected = false; break;
                case ui::PageCommand::DeviceBatteryBrandColorsOn: dp.brandColors = true; break;
                case ui::PageCommand::DeviceBatteryBrandColorsOff: dp.brandColors = false; break;
                case ui::PageCommand::DeviceBatteryAutoDetectOn: dp.autoDetectUnknown = true; break;
                case ui::PageCommand::DeviceBatteryAutoDetectOff: dp.autoDetectUnknown = false; break;
                case ui::PageCommand::DeviceBatteryPauseFullscreenOn: dp.pauseOnFullscreen = true; break;
                case ui::PageCommand::DeviceBatteryPauseFullscreenOff: dp.pauseOnFullscreen = false; break;
                case ui::PageCommand::DeviceBatteryPauseMaximizedOn: dp.pauseOnMaximized = true; break;
                case ui::PageCommand::DeviceBatteryPauseMaximizedOff: dp.pauseOnMaximized = false; break;
                default: break;
            }
            const bool saved = ApplyDataPrefs(dp);
            return State(true, saved);
        }

        auto next = prefs;
        switch (command) {
            case ui::PageCommand::DeviceBatteryEnable: next.enabled = true; break;
            case ui::PageCommand::DeviceBatteryDisable: next.enabled = false; break;
            case ui::PageCommand::DeviceBatteryLiquidGlass: next.acrylic = false; next.frosted = false; next.transparent = false; break;
            case ui::PageCommand::DeviceBatteryFrostedGlass: next.acrylic = false; next.frosted = true; next.transparent = false; break;
            case ui::PageCommand::DeviceBatteryAcrylic: next.acrylic = true; next.frosted = false; next.transparent = false; break;
            case ui::PageCommand::DeviceBatteryMaterialNone: next.acrylic = false; next.frosted = false; next.transparent = true; break;
            case ui::PageCommand::DeviceBatteryReset: {
                device_battery::Preferences defaults;
                const bool dataSaved = ApplyDataPrefs(defaults);
                next = FittedForStyle(widget::Defaults(kLimits), defaults.style);
                next.enabled = prefs.enabled;
                const bool winSaved = ApplyWindow(next);
                return State(true, dataSaved && winSaved);
            }
            default: return {};
        }
        const bool saved = ApplyWindow(next);
        return State(true, saved);
    }

    std::optional<std::wstring> HandleMessage(std::wstring_view raw) {
        if (stopped || applying || raw.size() > kMaxCommandCharacters ||
            raw.find(L"device-battery") == std::wstring_view::npos) {
            return {};
        }
        const auto msg = nlohmann::json::parse(raw, nullptr, false);
        if (!msg.is_object() || !msg.contains("scope") || msg["scope"] != "device-battery") return {};
        if (!msg.contains("version") || !msg["version"].is_number_integer() || msg["version"] != 1 ||
            !msg.contains("action") || !msg["action"].is_string()) {
            return State();
        }
        const std::string action = msg["action"].get<std::string>();
        if (action == "snapshot") return State();
        if (action == "refresh") {
            if (service) service->RefreshNow(0);
            return State();
        }
        if (!msg.contains("key") || !msg["key"].is_string()) return State();
        const std::string key = msg["key"].get<std::string>();
        if (key.empty() || key.size() > 256) return State();

        auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
        if (action == "rename" && msg.contains("alias") && msg["alias"].is_string()) {
            const std::string clean = device_battery::SanitizeAlias(msg["alias"].get<std::string>());
            if (clean.empty()) dp.aliases.erase(key);
            else dp.aliases[key] = clean;
            const bool saved = ApplyDataPrefs(dp);
            return State(true, saved);
        }
        if (action == "reset-name") {
            dp.aliases.erase(key);
            const bool saved = ApplyDataPrefs(dp);
            return State(true, saved);
        }
        if (action == "set-hidden" && msg.contains("hidden") && msg["hidden"].is_boolean()) {
            if (msg["hidden"].get<bool>()) dp.hiddenKeys.insert(key);
            else dp.hiddenKeys.erase(key);
            const bool saved = ApplyDataPrefs(dp);
            return State(true, saved);
        }
        return State();
    }

    void HandleNative(WidgetAction action, const widget::Preferences& bounds) {
        if (stopped || applying) return;
        const auto request = materialSelection;
        if (request && (action == WidgetAction::Liquid || action == WidgetAction::Frosted ||
                        action == WidgetAction::Transparent || action == WidgetAction::Acrylic)) {
            request(action == WidgetAction::Transparent ? ui::PageCommand::DeviceBatteryMaterialNone
                  : action == WidgetAction::Liquid ? ui::PageCommand::DeviceBatteryLiquidGlass
                  : action == WidgetAction::Acrylic ? ui::PageCommand::DeviceBatteryAcrylic
                  : ui::PageCommand::DeviceBatteryFrostedGlass,
                    window.Handle());
            return;
        }
        if (action == WidgetAction::Settings) {
            if (openSettings) openSettings();
            return;
        }
        const auto next = widget_session::ActionPreferences(action, prefs, bounds, kLimits, false);
        if (!next) return;
        const auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
        const bool ok = ApplyWindow(action == WidgetAction::Reset ? FittedForStyle(*next, dp.style) : *next);
        if (notify) notify(State(), !ok);
    }

    void HandleMenuCommand(UINT command) {
        if (stopped || applying) return;
        if (command == LumeWidgetMenu::PanelActionCommand) {
            if (service) service->RefreshNow(0);
            return;
        }
        if (command >= LumeWidgetMenu::PanelStyleCommand &&
            command < LumeWidgetMenu::PanelStyleCommand + device_battery::kWidgetStyles) {
            auto dp = service ? service->GetPreferences() : device_battery::Preferences{};
            dp.style = static_cast<int>(command - LumeWidgetMenu::PanelStyleCommand) + 1;
            const bool ok = ApplyDataPrefs(dp, true);
            if (notify) notify(State(), !ok);
        }
    }

    void RepaintFromService() {
        pending = false;
        if (stopped) return;
        if (window.Handle() && window.ContentVisible()) window.Paint();
        if (!applying && notify) notify(State(), false);
    }

    void NotifySnapshotUpdated() {
        if (stopped || applying) return;
        if (window.Handle() && window.ContentVisible()) window.Paint();
        if (notify) notify(State(), false);
    }

    void Shutdown() {
        if (stopped) return;
        stopped = true;
        if (service && subscriptionToken) {
            service->UnsubscribeSnapshots(subscriptionToken);
            subscriptionToken = 0;
        }
        StopRuntime();
    }

    std::string path;
    std::shared_ptr<WirelessBatteryService> service;
    std::uint64_t subscriptionToken = 0;
    Notify notify;
    std::function<void()> openSettings;
    MaterialSelectionHandler materialSelection;
    LocalSettingsFileStore localFiles;
    widget::PreferencesStore store;
    widget::LoadedPreferences loaded;
    widget::Preferences prefs;
    bool english = false;
    bool stopped = false;
    bool applying = false;
    std::wstring error;
    std::atomic<HWND> target{nullptr};
    std::atomic<bool> pending{false};
    NativeWidgetWindow window;
};

DeviceBatterySession::DeviceBatterySession(HINSTANCE instance,
                                           std::string widgetPrefsPath,
                                           std::shared_ptr<WirelessBatteryService> service,
                                           Notify notify,
                                           std::function<void()> openSettings,
                                           settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(widgetPrefsPath), std::move(service),
                                   std::move(notify), std::move(openSettings), files)) {}

DeviceBatterySession::~DeviceBatterySession() = default;
bool DeviceBatterySession::Restore() { return impl_->Restore(); }
void DeviceBatterySession::SetEnglish(bool english) {
    impl_->english = english;
    if (impl_->window.Handle()) impl_->window.Paint();
}
void DeviceBatterySession::SetMaterialSelectionHandler(MaterialSelectionHandler handler) {
    impl_->materialSelection = std::move(handler);
}
std::optional<std::wstring> DeviceBatterySession::HandlePage(ui::PageCommand command) {
    return impl_->HandlePage(command);
}
std::optional<std::wstring> DeviceBatterySession::HandleMessage(std::wstring_view raw) {
    return impl_->HandleMessage(raw);
}
void DeviceBatterySession::NotifySnapshotUpdated() { impl_->NotifySnapshotUpdated(); }
std::wstring DeviceBatterySession::State() const { return impl_->State(); }
void DeviceBatterySession::Shutdown() { impl_->Shutdown(); }
bool DeviceBatterySession::Running() const { return impl_->Running(); }
HWND DeviceBatterySession::Handle() const { return impl_->window.Handle(); }
const widget::Preferences& DeviceBatterySession::Snapshot() const { return impl_->prefs; }

}  // namespace lume::shell
