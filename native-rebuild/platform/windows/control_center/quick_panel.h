#pragma once
#include "platform/windows/control_center/quick_panel_view.h"
#include <functional>
#include <memory>

namespace lume::platform::windows::control_center {
struct DockSnapshot {
    DockSystemTrayStatus status;
    std::wstring network;
    bool quiet = false, awake = false;
};
struct PanelAnchor {
    RECT capsule{}, bar{};
    dock::Edge edge = dock::Edge::Bottom;
    unsigned dpi = 96;
};
class QuickPanel {
public:
    using Action = std::function<void(Command, int value)>;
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
