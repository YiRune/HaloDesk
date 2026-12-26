#pragma once
#include "platform/windows/control_center/panel_backend.h"
#include "platform/windows/control_center/panel_usage.h"

namespace lume::platform::windows::control_center {
// Owned by the Dock STA. Lives across popup opens so animations never start disk or CLI reads.
class PanelFeed {
    std::shared_ptr<Backend> backend_;
    ULONGLONG accentDue_ = 0, localDue_ = 0, cliDue_ = 0, refreshDue_ = 0;
    std::vector<UsageWindow> local_, cli_;
    UsageSummary summary_;
    unsigned accent_ = 0x7aa2f7;
    void Publish();
public:
    void Poll(HWND owner, UINT message, bool refresh = false);
    void Dispatch(UINT_PTR generation);
    void Stop();
    const UsageSummary& Usage() const { return summary_; }
    unsigned Accent() const { return accent_; }
};
} // namespace lume::platform::windows::control_center
