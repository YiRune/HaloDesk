#pragma once

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lume::shell {

// Both the native running marker and Smooth's click-to-wake use this snapshot.
inline unsigned DockTrayDemand(bool nativeTray, bool canWake, bool wechat, bool qq) {
    return nativeTray || canWake ? (wechat ? 1u : 0u) | (qq ? 2u : 0u) : 0u;
}

// Protected by the telemetry mutex. Only the single worker consumes changes.
// A change while it is unlocked also invalidates the outstanding result (even A -> B -> A).
struct DockTelemetryDemand {
    unsigned tray = 0;
    std::vector<std::wstring> candidates;
    bool trayDirty = false, recycleDirty = false;
    bool reloadLinks = false;
    bool trayReady = false;

    bool SelectTray(unsigned mask) {
        if (tray == mask) return false;
        tray = mask;
        trayDirty = true;
        trayReady = false;
        return true;
    }
    bool SelectIcons(std::vector<std::wstring> paths, bool reload) {
        std::sort(paths.begin(), paths.end());
        if (paths == candidates && (!reload || paths.empty())) return false;
        candidates = std::move(paths);
        reloadLinks |= reload;
        recycleDirty = true;
        return true;
    }
    static bool IsShortcut(const std::wstring& path) {
        return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".lnk") == 0;
    }
    // A pinned desktop link can change even with Launchpad turned off.
    // Recheck the accepted paths on the worker, coalescing shell bursts.
    bool ReloadShortcuts() {
        if (reloadLinks || std::none_of(candidates.begin(), candidates.end(), IsShortcut)) return false;
        recycleDirty = reloadLinks = true;
        return true;
    }
    bool Pending() const { return (trayDirty && tray) || (recycleDirty && !candidates.empty()); }
    bool TakeTray(std::uint64_t now, std::uint64_t last, bool force) {
        trayDirty = false;
        return tray && (force || !trayReady || now - last >= 3000);
    }
    bool PublishTray(bool changed) {
        if (!tray || trayDirty || (trayReady && !changed)) return false;
        trayReady = true;
        return true;
    }
    std::optional<std::vector<std::wstring>> TakeIcons() {
        if (!std::exchange(recycleDirty, false)) return std::nullopt;
        return candidates;
    }
};

// Worker-only cache bounded by the accepted icon viewport. Reuse classification
// across scrolling and reordering, but re-read a shortcut on desktop changes.
struct DockRecycleLinks {
    std::map<std::wstring, std::optional<bool>> links;
    std::vector<std::wstring> icons;
    std::vector<std::wstring> retired;
    std::uint64_t retryAt = 0;

    template<class Resolve>
    bool Update(std::uint64_t now, const std::optional<std::vector<std::wstring>>& paths,
                bool reload, Resolve resolve) {
        retired.clear();
        if (!paths && (!retryAt || now < retryAt)) return false;
        if (paths) {
            auto previous = std::move(links);
            links.clear();
            for (const auto& path : *paths) {
                auto old = previous.find(path);
                links.emplace(path, !reload && old != previous.end() ? old->second : std::nullopt);
            }
        }
        std::vector<std::wstring> next;
        const bool retry = retryAt && now >= retryAt;
        retryAt = 0;
        for (auto& [path, bin] : links) {
            if (!bin) bin = resolve(path);
            // A temporarily inaccessible link is not a permanent negative.
            if (!bin) retryAt = now + (retry ? 30000 : 5000);
            if (bin.value_or(false)) next.push_back(path);
        }
        if (next == icons && !reload) return false;
        // If a visible shortcut stops targeting the bin there may be no bin
        // left to poll. Invalidate that old bitmap once, not on later ticks.
        if (reload) for (const auto& path : icons) {
            const auto current = links.find(path);
            if (current != links.end() && current->second == false) retired.push_back(path);
        }
        icons = std::move(next);
        return true;
    }
};

// Worker-only. A new viewport can reuse stale cached icons even if the bin
// hasn't changed since the last visit. Republish once on the first valid read.
struct DockRecycleSample {
    std::optional<bool> empty;
    std::optional<std::uint64_t> last;
    bool failed = false;

    bool Due(bool wanted, std::uint64_t now, bool force) const {
        return wanted && (force || !last || now - *last >= 2500);
    }
    bool Publish(std::uint64_t now, std::optional<bool> value) {
        last = now;
        if (!value && !failed) last.reset(); // first failure retries on the next normal wake
        failed = !value;
        if (!value || empty == value) return false;
        empty = value;
        return true;
    }
};

} // namespace lume::shell
