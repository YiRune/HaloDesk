#pragma once

#include <cstdint>

namespace lume::shell {
// The 300 ms cadence is for IME, launch and panel interactions. The idle
// capsule still repairs a missed foreground event and ticks at the minute edge.
inline constexpr unsigned DockStatusDelay(bool interactive, unsigned elapsedInMinute) {
    const unsigned interval = interactive ? 300u : 1000u;
    const unsigned remaining = 60000u - elapsedInMinute % 60000u;
    return remaining < interval ? remaining : interval;
}

inline constexpr unsigned DockTelemetryDelay(bool imeEnabled, bool hasImeTarget) {
    return imeEnabled && hasImeTarget ? 300u : 1000u;
}

// New/destroyed/minimized windows always force an immediate full pass. A
// stable, event-backed list may use two cheap checks between full passes.
class DockRunningRefresh {
    std::uint64_t lastCheck_ = 0, lastScan_ = 0;
    bool stable_ = false;
public:
    template<class Validate>
    bool Due(std::uint64_t now, bool forced, bool events, Validate validate) {
        if (!forced && lastCheck_ && now - lastCheck_ < 3000) return false;
        lastCheck_ = now;
        if (!forced && events && stable_ && now - lastScan_ < 9000 && validate()) return false;
        lastScan_ = now;
        return true;
    }
    void Published(bool changed) { stable_ = !changed; }
};
} // namespace lume::shell
