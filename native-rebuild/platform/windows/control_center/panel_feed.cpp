// Smooth 54532c4, core/src/usage.rs (Fullest, Left) and shell/src/jobs.rs.
// Adapted for HaloDesk 2026-12-27, GPL-3.0-only. See vendor/smooth/SOURCES.md.
#include "platform/windows/control_center/panel_feed.h"
#include "platform/windows/control_center/panel_accent.h"
#include "platform/windows/control_center/panel_antigravity.h"
#include "platform/windows/control_center/panel_session_menu.h"
#include <cmath>
#include <ctime>

namespace lume::platform::windows::control_center {
namespace {
std::wstring ResetTime(std::int64_t seconds) {
    std::tm time{};
    wchar_t text[48]{};
    if (seconds <= 0 || _localtime64_s(&time, &seconds) != 0 ||
        !std::wcsftime(text, 48, L"%m/%d %H:%M 重置", &time)) return L"重置时间未知";
    return text;
}
std::wstring Period(std::int64_t seconds) {
    if (seconds <= 0) return {};
    if (seconds % 86400 == 0) return std::to_wstring(seconds / 86400) + L" 天";
    if (seconds % 3600 == 0) return std::to_wstring(seconds / 3600) + L" 小时";
    if (seconds % 60 == 0) return std::to_wstring(seconds / 60) + L" 分钟";
    return std::to_wstring(seconds) + L" 秒";
}
}
std::wstring UsageCaption(const UsageWindow& window) {
    // Preserve the provider key for ring aggregation and the raw label for diagnostics.
    const auto period = Period(window.seconds);
    if (window.provider != L"Antigravity") {
        const auto& detail = window.label.empty() ? period : window.label;
        return detail.empty() ? window.provider : window.provider + L" · " + detail;
    }
    const auto split = window.label.rfind(L" - ");
    auto group = window.label.substr(0, split);
    constexpr std::wstring_view suffix = L" models";
    if (group.size() >= suffix.size() && _wcsicmp(group.c_str() + (group.size() - suffix.size()), suffix.data()) == 0)
        group.resize(group.size() - suffix.size());
    if (const auto join = group.find(L" and "); join != std::wstring::npos) group.replace(join, 5, L"/");
    auto caption = group.empty() ? std::wstring(L"反重力") : L"反重力 · " + group;
    if (!period.empty()) caption += L" · " + period;
    else if (split != std::wstring::npos) caption += L" · " + window.label.substr(split + 3);
    return caption;
}
void UsageResets::Observe(const std::vector<UsageWindow>& windows, std::int64_t now) {
    for (const auto& w : windows) {
        if (w.provider.empty() || w.resetsAt <= now || !std::isfinite(w.used)) continue;
        // A new snapshot can arrive just before the Dock's next status tick.
        // Keep any due window until TakeDue has consumed it.
        const auto it = std::find_if(pending_.begin(), pending_.end(), [&](const auto& prev) {
            return prev.resetsAt > now && prev.provider == w.provider &&
                   prev.label == w.label && prev.seconds == w.seconds;
        });
        if (it != pending_.end()) *it = w;
        else if (pending_.size() < 128) pending_.push_back(w);
    }
}

std::vector<UsageWindow> UsageResets::TakeDue(std::int64_t now) {
    std::vector<UsageWindow> due;
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const auto& window) {
        if (window.resetsAt > now) return false;
        // No backlog on resume and no alerts for windows that were unused.
        if (now - window.resetsAt <= 120 && window.used > 0) due.push_back(window);
        return true;
    }), pending_.end());
    return due;
}

std::vector<std::wstring> PanelFeed::TakeResetCaptions() {
    const auto now = std::time(nullptr);
    std::vector<std::wstring> captions;
    for (const auto& window : resets_.TakeDue(now)) {
        const auto caption = UsageCaption(window);
        if (std::find(captions.begin(), captions.end(), caption) == captions.end()) captions.push_back(caption);
        if (window.provider == L"Antigravity") {
            if (!summary_.refreshing) cliDue_ = std::min(cliDue_, refreshDue_);
        } else localDue_ = 0;
    }
    if (!captions.empty()) Publish();
    return captions;
}

void PanelFeed::Publish() {
    const auto now = std::time(nullptr);
    auto list = std::make_shared<std::vector<UsageLine>>();
    int peak = -1;
    std::vector<std::wstring> providers;
    summary_.rings.fill(-1);
    for (const auto* source : {&local_, &cli_}) for (const auto& w : *source) {
        if ((w.resetsAt > 0 && w.resetsAt <= now) || !std::isfinite(w.used)) continue;
        const int used = static_cast<int>(std::lround(std::clamp(w.used, 0., 100.)));
        peak = std::max(peak, used);
        const auto it = std::find(providers.begin(), providers.end(), w.provider);
        const auto i = static_cast<std::size_t>(it - providers.begin());
        if (it == providers.end()) providers.push_back(w.provider);
        if (i < summary_.rings.size()) summary_.rings[i] = std::max(summary_.rings[i], used);
        list->push_back({UsageCaption(w), ResetTime(w.resetsAt), used});
    }
    summary_.lines = std::move(list);
    summary_.used = peak;
}

void PanelFeed::CheckUpdates(HWND owner, UINT message, bool opening) {
    const auto now = GetTickCount64();
    // Keep a warm snapshot without probing WUA on every Dock status tick.
    static constexpr ULONGLONG interval = 120000, onOpen = 15000;
    if (checkingUpdates_ || now + (opening ? interval - onOpen : 0) < updateDue_) return;
    if (!backend_) backend_ = std::make_shared<Backend>(message);
    checkingUpdates_ = true;
    backend_->Async(owner, [this] {
        const auto pending = WindowsUpdatePending();
        return [this, pending] {
            updatePending_ = pending;
            checkingUpdates_ = false;
            updateDue_ = GetTickCount64() + interval;
        };
    });
}

void PanelFeed::Poll(HWND owner, UINT message, bool refresh) {
    CheckUpdates(owner, message);
    const auto now = GetTickCount64();
    if (refresh && now >= refreshDue_) {
        localDue_ = cliDue_ = 0;
    }
    if (now < accentDue_ && now < localDue_ && now < cliDue_) return;
    if (!backend_) backend_ = std::make_shared<Backend>(message);
    if (now >= accentDue_) {
        accentDue_ = now + 60000;
        backend_->Async(owner, [this] {
            const auto color = ReadPanelAccent();
            return [this, color] { accent_ = color; };
        });
    }
    if (now >= localDue_) {
        localDue_ = now + 120000;
        backend_->Async(owner, [this] {
            std::vector<UsageWindow> local;
            try { local = ReadUsage(); } catch (...) {}
            return [this, data = std::move(local)]() mutable {
                local_ = std::move(data);
                resets_.Observe(local_, std::time(nullptr));
                Publish();
            };
        });
    }
    if (now >= cliDue_) {
        cliDue_ = now + 900000;
        refreshDue_ = now + 60000;
        summary_.refreshing = true;
        backend_->Async(owner, [this] {
            std::vector<UsageWindow> cli;
            try { cli = ReadAntigravityUsage(); } catch (...) {}
            return [this, data = std::move(cli)]() mutable {
                summary_.cliUnavailable = data.empty();
                // Treat CLI failures as unavailable, never as a zero balance.
                // Retry without waiting a whole normal background interval.
                if (summary_.cliUnavailable) cliDue_ = GetTickCount64() + 120000;
                cli_ = std::move(data);
                resets_.Observe(cli_, std::time(nullptr));
                summary_.refreshing = false;
                Publish();
            };
        });
    }
}
void PanelFeed::Dispatch(UINT_PTR generation) {
    if (backend_) backend_->Dispatch(generation);
}
void PanelFeed::Stop() {
    if (backend_) backend_->Begin();
    backend_.reset();
    accentDue_ = localDue_ = cliDue_ = refreshDue_ = 0;
    updateDue_ = 0;
    checkingUpdates_ = updatePending_ = false;
    local_.clear();
    cli_.clear();
    resets_ = {};
    summary_ = {};
}
} // namespace lume::platform::windows::control_center
