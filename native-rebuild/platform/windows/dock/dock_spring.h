#pragma once
#include "core/ui/smooth_motion.h"
#include <windows.h>
#include <cmath>

namespace lume::platform::windows {
// Keep the frame-integrated interface shared with Launchpad. Smooth's closed
// form also handles critical damping (feedback and sink) and preserves velocity.
struct DockSpring {
    float value = 0, velocity = 0;
    bool Step(float target, float dt, smooth::Spring spring, float epsilon, bool reducedMotion) {
        if (value == target && velocity == 0) return false;
        const auto next = spring.At(value, velocity, target, dt);
        if (reducedMotion || (std::abs(next.value - target) <= epsilon && std::abs(next.velocity) <= epsilon * spring.omega)) {
            value = target;
            velocity = 0;
            return false;
        }
        value = next.value;
        velocity = next.velocity;
        return true;
    }
    bool Step(float target, float dt, float omega, float zeta, float epsilon, bool reducedMotion) {
        return Step(target, dt, {omega, zeta}, epsilon, reducedMotion);
    }
};

// Ported 2026-12-26 from Smooth 54532c4, crates/shell/src/{overlay,surface}.rs
// and crates/compose/src/{play,glass}.rs. Smooth contributors, GPL-3.0-only.
namespace dock_motion {
// Match the outgoing motion to the same distance-dependent entry spring.
// Critical damping keeps a disappearing island from bouncing back on screen.
inline constexpr smooth::Spring Travel(bool show, float nearFactor, int bounce = 2) {
    return smooth::WithBounce(smooth::Emerge(nearFactor), show ? bounce : 0);
}
// Keep the glass visible during travel instead of front-loading the fade.
inline float RetreatFade(float elapsed) {
    const float t = std::clamp(elapsed / smooth::Popover, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
// Dock is also built in the C++17 configuration.
constexpr float Mix(float a, float b, float t) { return t == 1.f ? b : a + (b - a) * t; }
// Composition cubic-bezier(.16,1,.3,1) used by fade and zoom.
inline float Ease(float t) {
    if (t <= 0.f || t >= 1.f) return std::clamp(t, 0.f, 1.f);
    float u = t;
    for (int i = 0; i < 5; ++i)
        u -= (((.58f * u - .06f) * u + .48f) * u - t) / ((1.74f * u - .12f) * u + .48f);
    const float left = 1.f - u;
    return 1.f - left * left * left;
}
struct Carrier {
    float x = 0, y = 0, scale = 1, opacity = 1;
    smooth::Animated along, down, zoom{1.f};
    double start = 0;
    float from = 1;
    bool entering = true;

    void Snap(bool show) {
        along.Set(x = 0);
        down.Set(y = 0);
        zoom.Set(scale = 1);
        start = 0;
        entering = show;
        from = opacity = show ? 1.f : 0.f;
    }
    // Distances are measured to each island's nearest edge, in Dock DIPs.
    float Carry(double now, bool show, float pull, float distance, float first, float last) {
        const float nearFactor = std::max(0.f, 1.f - distance / 600.f);
        const auto spring = Travel(show, nearFactor);
        const bool stowed = opacity == 0.f;
        const bool resting = along.Settled(now) && down.Settled(now) && zoom.Settled(now);
        const float delay = show ? (stowed ? smooth::Wave(distance - first) : 0.f)
                                 : (resting ? smooth::Wave((last - distance) * .4f) : 0.f);
        if (show && stowed) {
            along.Set(pull);
            down.Set(76.f);
            zoom.Set(.66f - .36f * nearFactor);
        }
        start = now + delay;
        from = opacity;
        entering = show;
        along.Go(start, show ? 0.f : pull * .6f, spring);
        down.Go(start, show ? 0.f : 76.f, spring);
        zoom.Go(start, show ? 1.f : .72f, spring);
        Sample(now);
        return delay;
    }
    bool Sample(double now) {
        x = along.Value(now);
        y = down.Value(now);
        scale = zoom.Value(now);
        const float elapsed = static_cast<float>(now - start);
        if (!entering) {
            opacity = Mix(from, 0.f, RetreatFade(elapsed));
            return elapsed < smooth::Popover;
        }
        opacity = Mix(from, 1.f, Ease(elapsed / smooth::ContentOut));
        return elapsed < smooth::ContentOut || !along.Settled(now) || !down.Settled(now) || !zoom.Settled(now);
    }
};
}  // namespace dock_motion
// Animation time in seconds from the high-resolution counter. GetTickCount64
// advances in ~15.6 ms steps, which made fast displays alternate between
// frozen and jumping frames.
inline double AnimationSeconds() {
    static const double period = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return 1.0 / static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * period;
}
// Icon magnification: bouncy, like Nexus. Positions: firmer, like the organizer.
inline constexpr float MagnifyOmega = 24, MagnifyZeta = .68f, SlideOmega = 26, SlideZeta = .78f;
}  // namespace lume::platform::windows
