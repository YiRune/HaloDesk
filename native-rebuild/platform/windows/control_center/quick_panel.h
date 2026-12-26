#pragma once
#include "platform/windows/control_center/quick_panel_view.h"
#include <functional>
#include <memory>

namespace lume::platform::windows::control_center {
class StartGestures;
struct DockSnapshot {
    DockSystemTrayStatus status;
    std::wstring network;
    bool quiet = false, focus = false;
    UsageSummary usage{};
    int remaining = 0;  // seconds, negative while paused
    unsigned timerTotal = 0;
};
struct PanelAnchor {
    RECT capsule{}, bar{};
    dock::Edge edge = dock::Edge::Bottom;
    unsigned dpi = 96;
    bool background = false;
    Page entry = Page::Main;
    using Pins = std::vector<std::wstring>;
    Pins pins, hidden;
    std::function<bool(const Pins&, const Pins&)> savePins;
    std::function<bool(const std::wstring&)> isDockPinned;
    std::function<bool(const std::wstring&, bool)> setDockPin;
    std::function<bool(HWND, POINT, const std::wstring&)> showShellMenu;
    DockStatusLayout layout{};
    std::function<void(bool)> expanded;
    HWND statusOwner = nullptr; // identity only, never a Win32 parent
    TrayOrder order;
    std::function<bool(const TrayOrder&)> saveOrder;
    // DockSession owns the watcher and outlives this panel.
    dock_sources::SystemNotificationWatcher* notifications = nullptr;
    IslandTodoSource todos;
    MediaTransport media;
    std::vector<std::string> quickTileOrder;
    std::function<bool(const std::vector<std::string>&)> saveQuickTiles;
    std::shared_ptr<StartGestures> startGestures;
    WPARAM startPress = 0;
    unsigned bounce = 1;
};
class QuickPanel {
public:
    using Action = std::function<void(Command, int value)>;
    bool StartTray();
    void StopTray();
    void ToggleNative(const PanelAnchor&);
    std::shared_ptr<const WidgetBitmap> StatusImage(const DockSystemTrayStatus&, const DockStatusLayout&);
    QuickPanel();
    ~QuickPanel();
    bool Toggle(PanelAnchor, const DockSnapshot&, Action);
    void Update(const DockSnapshot&);
    bool Visible() const;
    bool Contains(POINT) const;
    bool DismissToStatus(HWND owner);
    void Hide();
    void Stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace lume::platform::windows::control_center
