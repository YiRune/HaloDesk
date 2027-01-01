#pragma once

namespace lume::shell {
enum class DockWinAction { Windows, SmoothStart, ToggleDock };

struct DockShortcuts {
    bool quickPanel = false;
    DockWinAction win = DockWinAction::Windows;
};

// Foreground game ownership is independent of being paused. The Dock may
// be fully interactive while the rest of the desktop remains suspended.
inline constexpr DockShortcuts SelectDockShortcuts(bool ready, bool verification, bool paused,
        bool game, bool capturing, bool nativePanel, bool smoothStart) {
    if (!ready || verification || capturing) return {};
    if (game) return {false, DockWinAction::ToggleDock};
    if (paused) return {};
    return {!nativePanel, smoothStart ? DockWinAction::SmoothStart : DockWinAction::Windows};
}
} // namespace lume::shell
