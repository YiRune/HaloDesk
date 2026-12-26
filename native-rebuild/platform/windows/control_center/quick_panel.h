#pragma once
#include "platform/windows/control_center/quick_panel_view.h"
#include <functional>
#include <memory>

namespace lume::platform::windows::control_center {
struct DockSnapshot {
    DockSystemTrayStatus status;
    std::wstring network;
    bool quiet = false, focus = false;
    std::vector<std::string> pins;
};
struct PanelAnchor {
    RECT capsule{}, bar{};
    dock::Edge edge = dock::Edge::Bottom;
    unsigned dpi = 96;
    bool background = false;
    DockStatusLayout layout{};
    std::function<void(bool)> expanded;
    std::function<bool(const std::string&, bool)> pin;
};
class QuickPanel {
public:
    using Action = std::function<void(Command, int value)>;
    using TrayUpdate = std::function<void(const std::vector<TrayItem>&)>;
    void SetTrayUpdate(TrayUpdate callback);
    std::shared_ptr<const WidgetBitmap> StatusImage(const DockSystemTrayStatus&, const DockStatusLayout&);
    void RefreshTray();
    void ActivateTray(const TrayItem& item, bool context);
    QuickPanel();
    ~QuickPanel();
    bool Toggle(PanelAnchor, const DockSnapshot&, Action);
    void Update(const DockSnapshot&);
    bool Visible() const;
    bool Contains(POINT) const;
    void Hide();
    void Stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace lume::platform::windows::control_center
