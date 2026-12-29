#include "notification_router.h"

namespace lume::notifications {

RouteDecision RouteNotification(NotificationCategory category, const RouteContext& ctx) noexcept {
    if (ctx.fullscreenOrBorderless) {
        return {PresentationTarget::None, true, "fullscreen-or-borderless"};
    }
    if (ctx.focusActive) {
        return {PresentationTarget::None, true, "focus"};
    }
    if (ctx.doNotDisturb) {
        return {PresentationTarget::None, true, "quiet"};
    }

    auto preferSmooth = [&]() noexcept -> RouteDecision {
        if (ctx.dockVisible) {
            return {PresentationTarget::SmoothToast, true, "smooth"};
        }
        if (ctx.islandEnabled) {
            return {PresentationTarget::DynamicIsland, true, "dock-hidden-fallback-island"};
        }
        return {PresentationTarget::SmoothToast, true, "smooth-only"};
    };

    auto preferIsland = [&]() noexcept -> RouteDecision {
        if (ctx.islandEnabled) {
            return {PresentationTarget::DynamicIsland, true, "island"};
        }
        return {PresentationTarget::SmoothToast, true, "island-disabled-fallback-smooth"};
    };

    switch (ctx.mode) {
        case NotificationBubbleMode::Island:
            return preferIsland();
        case NotificationBubbleMode::SmoothBubble:
            // An explicit Smooth choice uses the work-area fallback without a Dock.
            return {PresentationTarget::SmoothToast, true, "smooth"};
        case NotificationBubbleMode::Auto:
        default:
            switch (category) {
                case NotificationCategory::SystemApp:
                case NotificationCategory::InstantMessage:
                    return preferSmooth();
                case NotificationCategory::Care:
                case NotificationCategory::Weather:
                case NotificationCategory::Battery:
                case NotificationCategory::Timer:
                case NotificationCategory::Usage:
                default:
                    return preferIsland();
            }
    }
}

const char* ToString(NotificationBubbleMode mode) noexcept {
    switch (mode) {
        case NotificationBubbleMode::Auto: return "auto";
        case NotificationBubbleMode::Island: return "island";
        case NotificationBubbleMode::SmoothBubble: return "smooth";
    }
    return "auto";
}

const char* ToString(NotificationCategory category) noexcept {
    switch (category) {
        case NotificationCategory::SystemApp: return "system_app";
        case NotificationCategory::InstantMessage: return "instant_message";
        case NotificationCategory::Care: return "care";
        case NotificationCategory::Weather: return "weather";
        case NotificationCategory::Battery: return "battery";
        case NotificationCategory::Timer: return "timer";
        case NotificationCategory::Usage: return "usage";
    }
    return "system_app";
}

const char* ToString(PresentationTarget target) noexcept {
    switch (target) {
        case PresentationTarget::None: return "none";
        case PresentationTarget::DynamicIsland: return "island";
        case PresentationTarget::SmoothToast: return "smooth_toast";
    }
    return "none";
}

} // namespace lume::notifications
