// Smooth 54532c4, core/src/usage.rs (Fullest, Left) and shell/src/jobs.rs.
// Adapted for HaloDesk 2026-12-27, GPL-3.0-only. See vendor/smooth/SOURCES.md.
#include "platform/windows/control_center/panel_feed.h"
#include "platform/windows/control_center/panel_accent.h"
#include "platform/windows/control_center/panel_antigravity.h"
#include "platform/windows/control_center/panel_session_menu.h"
#include <cmath>
#include <ctime>
#include <limits>

namespace lume::platform::windows::control_center {
namespace {
std::wstring Period(std::int64_t seconds) {
    if (seconds <= 0) return {};
    if (seconds % 86400 == 0) return std::to_wstring(seconds / 86400) + L" 天";
    if (seconds % 3600 == 0) return std::to_wstring(seconds / 3600) + L" 小时";
    if (seconds % 60 == 0) return std::to_wstring(seconds / 60) + L" 分钟";
    return std::to_wstring(seconds) + L" 秒";
}
std::wstring CompactPeriod(std::int64_t seconds) {
    if (seconds <= 0) return {};
    if (seconds % 86400 == 0) return std::to_wstring(seconds / 86400) + L"天";
    if (seconds % 3600 == 0) return std::to_wstring(seconds / 3600) + L"小时";
    if (seconds % 60 == 0) return std::to_wstring(seconds / 60) + L"分钟";
    return std::to_wstring(seconds) + L"秒";
}
std::wstring DisplayProvider(const std::wstring& provider) {
    return provider == L"Antigravity" ? std::wstring(L"反重力") : provider;
}
bool HasProvider(const std::vector<UsageWindow>& windows, std::wstring_view provider) {
    return std::any_of(windows.begin(), windows.end(),
                       [provider](const UsageWindow& w) { return w.provider == provider; });
}
}
std::wstring UsageCaption(const UsageWindow& window) {
    // Preserve the provider key for ring aggregation and the raw label for diagnostics.
    const auto period = Period(window.seconds);
    if (window.provider != L"Antigravity") {
        auto head = window.account.empty() ? window.provider : window.provider + L" · " + window.account;
        const auto& detail = window.label.empty() ? period : window.label;
        return detail.empty() ? head : head + L" · " + detail;
    }
    const auto split = window.label.rfind(L" - ");
    auto group = window.group.empty() ? window.label.substr(0, split) : window.group;
    constexpr std::wstring_view suffix = L" models";
    if (group.size() >= suffix.size() && _wcsicmp(group.c_str() + (group.size() - suffix.size()), suffix.data()) == 0)
        group.resize(group.size() - suffix.size());
    if (const auto join = group.find(L" and "); join != std::wstring::npos) group.replace(join, 5, L"/");
    std::wstring caption = L"反重力";
    if (!window.account.empty()) caption += L" · " + window.account;
    if (!group.empty()) caption += L" · " + group;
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
                   prev.account == w.account && prev.group == w.group &&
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
        if (!orca_.empty() || window.provider == L"Antigravity") {
            if (!summary_.refreshing) cliDue_ = std::min(cliDue_, refreshDue_);
        } else localDue_ = 0;
    }
    if (!captions.empty()) Publish();
    return captions;
}

bool PanelFeed::RefreshCountdowns() {
    return Publish();
}

void PanelFeed::UpdateAccounts(std::vector<UsageWindow> orca, std::vector<UsageWindow> cli) {
    const auto observedAt = std::time(nullptr);
    orca_ = std::move(orca);
    resets_.Observe(orca_, observedAt);
    if (HasProvider(orca_, L"Antigravity")) {
        cli_.clear();
        summary_.cliUnavailable = false;
    } else {
        // Preserve unrelated Orca cards while the CLI supplies Antigravity.
        // An unavailable account must not appear as zero percent used.
        cli_ = std::move(cli);
        summary_.cliUnavailable = cli_.empty();
        if (summary_.cliUnavailable) cliDue_ = GetTickCount64() + 120000;
        resets_.Observe(cli_, observedAt);
    }
    summary_.refreshing = false;
    Publish();
}

bool PanelFeed::Publish() {
    const auto now = std::time(nullptr);
    std::vector<std::wstring> orcaProviders;
    for (const auto& w : orca_) {
        if (!w.provider.empty() &&
            std::find(orcaProviders.begin(), orcaProviders.end(), w.provider) == orcaProviders.end()) {
            orcaProviders.push_back(w.provider);
        }
    }

    struct CollectedWindow {
        UsageWindow window;
        bool expired = false;
        int used = 0;
    };
    std::vector<CollectedWindow> collected;
    auto collect = [&](const std::vector<UsageWindow>& source, bool isLocal, bool isOrca) {
        for (const auto& w : source) {
            if (w.provider.empty() || !std::isfinite(w.used)) continue;
            if (!isOrca && !orcaProviders.empty() &&
                std::find(orcaProviders.begin(), orcaProviders.end(), w.provider) != orcaProviders.end()) {
                continue;
            }
            const bool expired = w.resetsAt > 0 && w.resetsAt <= now;
            if (expired && isLocal && !isOrca && w.activeAccount) continue;
            const int used = expired ? 0 : static_cast<int>(std::lround(std::clamp(w.used, 0., 100.)));
            collected.push_back({w, expired, used});
        }
    };
    collect(orca_, false, true);
    collect(cli_, false, false);
    collect(local_, true, false);

    struct GroupBucket {
        std::wstring key;
        std::wstring provider;
        std::wstring account;
        bool activeAccount = false;
        std::vector<std::pair<std::int64_t, UsageMetric>> summary;
        std::vector<UsageMetric> details;
    };
    std::vector<GroupBucket> groups;
    std::vector<std::wstring> providerOrder;
    std::vector<std::pair<std::wstring, std::vector<std::wstring>>> providerAccounts;
    for (const auto& item : collected) {
        const auto& w = item.window;
        if (std::find(providerOrder.begin(), providerOrder.end(), w.provider) == providerOrder.end()) {
            providerOrder.push_back(w.provider);
            providerAccounts.push_back({w.provider, {}});
        }
        auto accIt = std::find_if(providerAccounts.begin(), providerAccounts.end(),
                                  [&](const auto& pair) { return pair.first == w.provider; });
        if (accIt != providerAccounts.end() &&
            std::find(accIt->second.begin(), accIt->second.end(), w.account) == accIt->second.end()) {
            accIt->second.push_back(w.account);
        }

        const auto key = w.provider + L"|" + w.account;
        auto it = std::find_if(groups.begin(), groups.end(),
                               [&](const auto& g) { return g.key == key; });
        if (it == groups.end()) {
            groups.push_back({key, w.provider, w.account, w.activeAccount, {}, {}});
            it = groups.end() - 1;
        } else if (w.activeAccount) {
            it->activeAccount = true;
        }

        const auto period = CompactPeriod(w.seconds);
        const auto reset = FormatResetCountdown(w.resetsAt, now, item.expired ? 0.0 : w.used);
        if (!w.isDetail) {
            auto label = !period.empty() ? period : (!w.label.empty() ? w.label : DisplayProvider(w.provider));
            it->summary.push_back({w.seconds, UsageMetric{std::move(label), reset, item.used, item.expired}});
        } else {
            std::wstring label;
            if (!w.group.empty()) {
                label = !period.empty() ? (w.group + L" · " + period) : w.group;
            } else {
                label = !w.label.empty() ? w.label : period;
            }
            it->details.push_back(UsageMetric{std::move(label), reset, item.used, item.expired});
        }
    }

    // Order cards by provider discovery order, active accounts first within each provider.
    std::vector<std::size_t> order(groups.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const auto pa = static_cast<std::size_t>(
            std::find(providerOrder.begin(), providerOrder.end(), groups[a].provider) - providerOrder.begin());
        const auto pb = static_cast<std::size_t>(
            std::find(providerOrder.begin(), providerOrder.end(), groups[b].provider) - providerOrder.begin());
        if (pa != pb) return pa < pb;
        if (groups[a].activeAccount != groups[b].activeAccount) return groups[a].activeAccount;
        return a < b;
    });

    std::vector<UsageCard> cards;
    cards.reserve(groups.size());
    summary_.rings.fill(-1);
    int peak = -1;
    std::vector<std::wstring> ringProviders;
    for (const auto idx : order) {
        auto& g = groups[idx];
        const auto accIt = std::find_if(providerAccounts.begin(), providerAccounts.end(),
                                        [&](const auto& pair) { return pair.first == g.provider; });
        const bool multiAccount = accIt != providerAccounts.end() && accIt->second.size() > 1;
        const auto displayProvider = DisplayProvider(g.provider);

        UsageCard card;
        card.id = std::move(g.key);
        card.title = !g.account.empty() ? (displayProvider + L" · " + g.account) : displayProvider;
        card.activeAccount = g.activeAccount;
        card.multiAccount = multiAccount;

        std::stable_sort(g.summary.begin(), g.summary.end(), [](const auto& a, const auto& b) {
            const auto sa = a.first > 0 ? a.first : std::numeric_limits<std::int64_t>::max();
            const auto sb = b.first > 0 ? b.first : std::numeric_limits<std::int64_t>::max();
            return sa < sb;
        });
        for (auto& pair : g.summary) card.summary.push_back(std::move(pair.second));
        card.details = std::move(g.details);
        if (card.summary.empty() && !card.details.empty()) {
            card.summary = std::move(card.details);
            card.details.clear();
        }

        int cardPeak = 0;
        bool hasActiveMetric = false;
        for (const auto& m : card.summary) {
            if (!m.expired) {
                cardPeak = std::max(cardPeak, m.used);
                hasActiveMetric = true;
            }
        }
        if (!hasActiveMetric) {
            for (const auto& m : card.details) {
                if (!m.expired) {
                    cardPeak = std::max(cardPeak, m.used);
                    hasActiveMetric = true;
                }
            }
        }
        card.peakUsed = cardPeak;

        if (card.activeAccount && (!card.summary.empty() || !card.details.empty())) {
            peak = std::max(peak, cardPeak);
            const auto rit = std::find(ringProviders.begin(), ringProviders.end(), g.provider);
            const auto ri = static_cast<std::size_t>(rit - ringProviders.begin());
            if (rit == ringProviders.end()) ringProviders.push_back(g.provider);
            if (ri < summary_.rings.size()) summary_.rings[ri] = std::max(summary_.rings[ri], cardPeak);
        }
        cards.push_back(std::move(card));
    }

    const bool changed = !summary_.cards || *summary_.cards != cards;
    if (changed) summary_.cards = std::make_shared<std::vector<UsageCard>>(std::move(cards));
    summary_.lines.reset();
    summary_.used = peak;
    return changed;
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
            std::vector<UsageWindow> orca;
            try { orca = ReadOrcaAccountsUsage(); } catch (...) {}
            const bool orcaHasAg = HasProvider(orca, L"Antigravity");
            std::vector<UsageWindow> cli;
            if (!orcaHasAg) {
                try { cli = ReadAntigravityUsage(); } catch (...) {}
            }
            return [this, orcaData = std::move(orca), cliData = std::move(cli)]() mutable {
                UpdateAccounts(std::move(orcaData), std::move(cliData));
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
    orca_.clear();
    resets_ = {};
    summary_ = {};
}
} // namespace lume::platform::windows::control_center
