#pragma once

namespace lume::notifications {

enum class NotificationBubbleMode {
    Auto,
    Island,
    SmoothBubble
};

enum class NotificationCategory {
    SystemApp,
    InstantMessage,
    Care,
    Weather,
    Battery,
    Timer,
    Usage
};

enum class PresentationTarget {
    None,
    DynamicIsland,
    SmoothToast
};

struct RouteContext {
    NotificationBubbleMode mode = NotificationBubbleMode::Auto;
    bool doNotDisturb = false;
    bool focusActive = false;
    bool fullscreenOrBorderless = false;
    bool dockVisible = true;
    bool islandEnabled = true;
};

struct RouteDecision {
    PresentationTarget target = PresentationTarget::None;
    bool recordHistory = true; // Always true for ClockPage history even under DND/Focus/Fullscreen.
    const char* reason = "ready";
};

// Pure routing logic for Mode 3 notification presentation.
RouteDecision RouteNotification(NotificationCategory category, const RouteContext& ctx) noexcept;

const char* ToString(NotificationBubbleMode mode) noexcept;
const char* ToString(NotificationCategory category) noexcept;
const char* ToString(PresentationTarget target) noexcept;

} // namespace lume::notifications
