#pragma once
#include <algorithm>
#include <cmath>

namespace lume::platform::windows {

// Accumulates vertical/horizontal wheel deltas into discrete page steps and
// tracks rapid consecutive turns so Launchpad can keep up smoothly with fast
// multi-page scrolling while avoiding accidental double-turns from fractional
// high-res wheel or touchpad events.
struct LaunchpadWheelPager {
    static constexpr int NotchedFirstDelta = 120;  // 1 physical click -> 1 page immediately
    static constexpr int NotchedBurstDelta = 180;  // slight tolerance during rapid burst (<160ms)
    static constexpr int SmoothStepDelta = 240;    // high-res / touchpad fractional events
    static constexpr double BurstWindowSeconds = 0.16;
    static constexpr double IdleResetSeconds = 0.25;
    static constexpr double RapidStreakSeconds = 0.28;

    int remainder = 0;
    double lastWheelAt = 0;
    double lastTurnAt = 0;
    int lastWheelDirection = 0;
    int rapidStreak = 0;
    bool inBurst = false;
    bool smoothStream = false;

    void Reset() {
        remainder = 0;
        lastWheelAt = 0;
        lastTurnAt = 0;
        lastWheelDirection = 0;
        rapidStreak = 0;
        inBurst = false;
        smoothStream = false;
    }

    void ResetWheel() {
        remainder = 0;
        lastWheelAt = 0;
        lastWheelDirection = 0;
        inBurst = false;
        smoothStream = false;
    }

    // `rawDelta` is GET_WHEEL_DELTA_WPARAM(wParam).
    // Vertical wheel: positive (up) -> previous page (-), negative (down) -> next page (+).
    // Horizontal wheel: positive (right) -> next page (+), negative (left) -> previous page (-).
    int Accumulate(int rawDelta, bool horizontal, double nowSeconds) {
        const int signedDelta = horizontal ? rawDelta : -rawDelta;
        if (signedDelta == 0) return 0;
        const int dir = signedDelta > 0 ? 1 : -1;
        const double gap = lastWheelAt > 0 ? (nowSeconds - lastWheelAt) : 1e9;
        if (gap > IdleResetSeconds) {
            remainder = 0;
            inBurst = false;
            smoothStream = false;
        } else if (gap > BurstWindowSeconds) {
            inBurst = false;
            smoothStream = false;
        }
        if (lastWheelDirection != 0 && lastWheelDirection != dir) {
            remainder = 0;
            inBurst = false;
            smoothStream = false;
        }
        if (std::abs(rawDelta) < NotchedFirstDelta) {
            smoothStream = true;
        }
        lastWheelAt = nowSeconds;
        lastWheelDirection = dir;
        remainder += signedDelta;

        int steps = 0;
        for (;;) {
            const int threshold = smoothStream
                ? SmoothStepDelta
                : (inBurst ? NotchedBurstDelta : NotchedFirstDelta);
            if (std::abs(remainder) < threshold) break;
            if (remainder > 0) {
                remainder -= threshold;
                ++steps;
            } else {
                remainder += threshold;
                --steps;
            }
            inBurst = true;
        }
        return steps;
    }

    // Records a completed page turn and returns the current rapid-turn streak
    // (0 = single isolated turn, 1..4 = rapid consecutive, back-and-forth, or multi-page turn).
    int RecordTurn(int movedPages, double nowSeconds) {
        if (movedPages == 0) return rapidStreak;
        const bool rapid = lastTurnAt > 0 && (nowSeconds - lastTurnAt) <= RapidStreakSeconds;
        if (rapid) {
            rapidStreak = std::min(4, rapidStreak + std::max(1, std::abs(movedPages)));
        } else {
            rapidStreak = std::abs(movedPages) > 1 ? std::min(4, std::abs(movedPages)) : 0;
        }
        lastTurnAt = nowSeconds;
        return rapidStreak;
    }
};

}  // namespace lume::platform::windows
