#pragma once
#include "core/dock/dock_model.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace lume::platform::windows::dock_feedback {

inline constexpr double CoalesceSeconds         = 0.12;
inline constexpr double PendingTtlSeconds       = 0.40;
inline constexpr double MinimizeDelaySeconds    = 0.07;
inline constexpr double MinimizeDurationSeconds = 0.30;
inline constexpr double RestoreDelaySeconds     = 0.00;
inline constexpr double RestoreDurationSeconds  = 0.28;

inline constexpr double TotalSecondsFor(bool restore) noexcept {
    return restore ? (RestoreDelaySeconds + RestoreDurationSeconds)
                   : (MinimizeDelaySeconds + MinimizeDurationSeconds);
}

// Short-lived, identity-bound pending minimize catch recorded while the Dock is
// covered/auto-hidden. Never wakes FrameClock, creates timers, or raises the
// Dock; consumed once only if the Dock uncovers within PendingTtlSeconds.
struct PendingPulse {
    std::string key;
    double at = -1.0;
    bool valid = false;

    void Reset() noexcept {
        key.clear();
        at = -1.0;
        valid = false;
    }

    bool Arm(std::string_view motionKey, double now, bool enabled, bool isRestore) noexcept {
        if (!enabled || isRestore || motionKey.empty()) return false;
        key.assign(motionKey);
        at = now;
        valid = true;
        return true;
    }

    bool TakeIfFresh(std::string_view motionKey, double now, bool enabled) noexcept {
        if (!valid) return false;
        const bool match = enabled && !motionKey.empty() && key == motionKey &&
                           now >= at && (now - at) <= PendingTtlSeconds;
        if (!enabled || now < at || (now - at) > PendingTtlSeconds || match) {
            Reset();
        }
        return match;
    }
};

struct Pulse {
    double start = -1.0;
    bool active = false;
    bool restore = false;

    void Reset() noexcept {
        start = -1.0;
        active = false;
        restore = false;
    }

    // Coalesces rapid same-direction duplicates for the same Dock item/group,
    // while immediately honoring a direction reversal (minimize <-> restore)
    // without swallowing it or stacking amplitudes.
    bool Trigger(double now, bool enabled, bool isRestore) noexcept {
        if (!enabled) {
            Reset();
            return false;
        }
        if (active && restore == isRestore && now >= start && (now - start) < CoalesceSeconds) {
            return false;
        }
        start = now;
        active = true;
        restore = isRestore;
        return true;
    }

    bool ActiveAt(double now, bool enabled) const noexcept {
        return enabled && active && now >= start && (now - start) < TotalSecondsFor(restore);
    }

    bool Advance(double now, bool enabled) noexcept {
        if (!ActiveAt(now, enabled)) {
            Reset();
            return false;
        }
        return true;
    }
};

struct Transform {
    float scaleX = 1.f;
    float scaleY = 1.f;
    float shiftX = 0.f;  // DIP shift toward Dock screen edge (positive = down for Bottom)
    float shiftY = 0.f;
    bool moving = false;
};

// Directional visual-only feedback driven by real HSHELL_GETMINRECT IsIconic(source):
// - minimize (isRestore=false): 70ms lead delay, ~10% edge-anchored squash + soft rebound (370ms total)
// - restore  (isRestore=true):  immediate ~3 DIP inward lift + subtle expand + smooth settle (280ms total)
// Never modifies ItemRect, hit-boxes, layoutX, neighbors, or native IconBounds.
inline Transform Sample(const Pulse& pulse, double now, bool enabled, dock::Edge edge, int bounceLevel) noexcept {
    if (!pulse.ActiveAt(now, enabled)) return {};
    const double delay = pulse.restore ? RestoreDelaySeconds : MinimizeDelaySeconds;
    const double duration = pulse.restore ? RestoreDurationSeconds : MinimizeDurationSeconds;
    const double local = now - pulse.start - delay;
    if (local < 0.0) return {1.f, 1.f, 0.f, 0.f, true};
    const double u = std::clamp(local / duration, 0.0, 1.0);
    const double amplitude = bounceLevel <= 0 ? 0.65 : (bounceLevel >= 2 ? 1.15 : 1.0);
    constexpr double kPi = 3.14159265358979323846;

    float normalScale = 1.f;
    float crossScale = 1.f;
    float push = 0.f;  // >0 pushes toward Dock screen edge; <0 lifts toward desktop interior.
    if (pulse.restore) {
        const double envelope = std::pow(1.0 - u, 1.3);
        const double wave = std::sin(u * kPi) * envelope * amplitude;
        normalScale = static_cast<float>(std::clamp(1.0 + 0.10 * wave, 0.98, 1.08));
        crossScale  = static_cast<float>(std::clamp(1.0 + 0.06 * wave, 0.98, 1.06));
        push        = static_cast<float>(std::clamp(-6.0 * wave, -4.0, 0.0));
    } else {
        const double envelope = std::pow(1.0 - u, 1.85);
        const double wave = std::sin(u * kPi * (bounceLevel <= 0 ? 1.0 : 2.0)) * envelope * amplitude;
        normalScale = static_cast<float>(std::clamp(1.0 - 0.16 * wave, 0.86, 1.06));
        crossScale  = static_cast<float>(std::clamp(1.0 + 0.08 * wave, 0.96, 1.08));
        push        = static_cast<float>(std::clamp(4.5 * wave, -1.6, 3.8));
    }

    Transform out{};
    out.moving = true;
    switch (edge) {
    case dock::Edge::Top:
        out.scaleX = crossScale; out.scaleY = normalScale; out.shiftY = -push; break;
    case dock::Edge::Left:
        out.scaleX = normalScale; out.scaleY = crossScale; out.shiftX = -push; break;
    case dock::Edge::Right:
        out.scaleX = normalScale; out.scaleY = crossScale; out.shiftX = push; break;
    case dock::Edge::Bottom:
    default:
        out.scaleX = crossScale; out.scaleY = normalScale; out.shiftY = push; break;
    }
    return out;
}

template <class Rect>
inline Rect ApplyVisual(const Rect& base, const Transform& t, dock::Edge edge) noexcept {
    if (!t.moving || (t.scaleX == 1.f && t.scaleY == 1.f && t.shiftX == 0.f && t.shiftY == 0.f)) return base;
    const float w = base.width * t.scaleX;
    const float h = base.height * t.scaleY;
    float x = base.x + (base.width - w) * .5f + t.shiftX;
    float y = base.y + (base.height - h) * .5f + t.shiftY;
    // Anchor compression/lift on the Dock's screen-edge side so movement stays grounded.
    switch (edge) {
    case dock::Edge::Top:    y = base.y + t.shiftY; break;
    case dock::Edge::Left:   x = base.x + t.shiftX; break;
    case dock::Edge::Right:  x = base.x + (base.width - w) + t.shiftX; break;
    case dock::Edge::Bottom:
    default:                 y = base.y + (base.height - h) + t.shiftY; break;
    }
    return {x, y, w, h};
}

}  // namespace lume::platform::windows::dock_feedback
