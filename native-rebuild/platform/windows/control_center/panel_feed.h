#pragma once
#include "platform/windows/control_center/panel_backend.h"
#include "platform/windows/control_center/panel_usage.h"

namespace lume::platform::windows::control_center {
// Arm only deadlines observed in the future. Read failures must neither
// fabricate a reset nor lose an already scheduled reminder.
class UsageResets {
    std::vector<UsageWindow> pending_;
public:
    void Observe(const std::vector<UsageWindow>& windows, std::int64_t now);
    std::vector<UsageWindow> TakeDue(std::int64_t now);
};

// Owned by the Dock STA. Lives across popup opens so animations never start disk or CLI reads.
class PanelFeed {
    std::shared_ptr<Backend> backend_;
    ULONGLONG accentDue_ = 0, localDue_ = 0, cliDue_ = 0, refreshDue_ = 0;
    std::vector<UsageWindow> local_, cli_, orca_;
    UsageResets resets_;
    UsageSummary summary_;
    unsigned accent_ = 0x7aa2f7;
    ULONGLONG updateDue_ = 0;
    bool updatePending_ = false, checkingUpdates_ = false;
    bool Publish();
public:
    std::vector<std::wstring> TakeResetCaptions();
    bool RefreshCountdowns();
    // Publish one completed account query on the Dock thread. CLI data only
    // supplies Antigravity when that provider is absent from the Orca result.
    void UpdateAccounts(std::vector<UsageWindow> orca, std::vector<UsageWindow> cli);
    void Poll(HWND owner, UINT message, bool refresh = false);
    void Dispatch(UINT_PTR generation);
    void Stop();
    const UsageSummary& Usage() const { return summary_; }
    unsigned Accent() const { return accent_; }
    bool UpdatePending() const { return updatePending_; }
    void CheckUpdates(HWND owner, UINT message, bool opening = false);
};
} // namespace lume::platform::windows::control_center
