// Copyright (c) 2026 Smooth contributors. MIT, see vendor/smooth/LICENSE-MIT.
// C++ port of crates/motion/src/lib.rs (54532c4), 2026-12-26.
#pragma once

#include <algorithm>
#include <cmath>

namespace lume::smooth {
// Seconds throughout. Sample on the existing VBlank clock and preserve
// position and velocity on reversals (including mid-press).
struct Sample { float value, velocity; };
struct Spring {
    float omega, zeta;
    Sample At(float from, float velocity, float target, float seconds) const {
        if (seconds <= 0.f) return {from, velocity};
        const float dx = from - target, decay = zeta * omega;
        if (std::abs(zeta - 1.f) < .001f) {
            const float c = velocity + omega * dx, e = std::exp(-omega * seconds);
            const float x = dx + c * seconds;
            return {target + x * e, (c - omega * x) * e};
        }
        if (zeta < 1.f) {
            const float wd = omega * std::sqrt(1.f - zeta * zeta);
            const float b = (velocity + decay * dx) / wd;
            const float s = std::sin(wd * seconds), c = std::cos(wd * seconds);
            const float e = std::exp(-decay * seconds), x = e * (dx * c + b * s);
            return {target + x, -decay * x + e * wd * (b * c - dx * s)};
        }
        const float q = omega * std::sqrt(zeta * zeta - 1.f);
        const float r1 = -decay + q, r2 = -decay - q;
        const float c2 = (velocity - r1 * dx) / (r2 - r1);
        const float a = (dx - c2) * std::exp(r1 * seconds), b = c2 * std::exp(r2 * seconds);
        return {target + a + b, r1 * a + r2 * b};
    }
    float Settle() const {
        const float decay = zeta <= 1.f ? zeta : zeta - std::sqrt(zeta * zeta - 1.f);
        return -std::log(.0005f) / (omega * decay);
    }
};
// Scale the underdamped part, retaining the original angular frequency.
// Critical and overdamped motion (such as closing) is left alone.
inline constexpr Spring WithBounce(Spring spring, int level) {
    if (spring.zeta < 1.f && level < 2)
        spring.zeta = level == 0 ? 1.f : (spring.zeta + 1.f) * .5f;
    return spring;
}
inline constexpr Spring Panel{15.f, .78f}, Retreat{19.f, 1.f}, Follow{22.f, .82f};
inline constexpr Spring Feedback{32.f, 1.f}, Bounce{25.f, .42f}, Sink{24.f, 1.f};
inline constexpr float ContentIn = .150f, ContentOut = .080f, Popover = .140f, Bloom = .420f;
inline constexpr float PressScale = .955f, Lift = 3.f;
inline constexpr Spring Emerge(float nearFactor) {
    const float k = std::clamp(nearFactor, 0.f, 1.f);
    return {23.f + 4.f * k, .78f - .24f * k};
}
inline constexpr float Wave(float distanceDip) {
    return std::clamp(distanceDip / 8000.f, 0.f, .120f);
}

class Animated {
public:
    explicit Animated(float initial = 0.f) : from_(initial), target_(initial) {}
    float Target() const { return target_; }
    bool Settled(double now) const { return end_ <= now; }
    Sample At(double now) const {
        if (Settled(now)) return {target_, 0.f};
        return spring_.At(from_, velocity_, target_, static_cast<float>(now - start_));
    }
    float Value(double now) const { return At(now).value; }
    void Set(float value) { from_ = target_ = value; velocity_ = 0.f; start_ = end_ = 0.; }
    void Go(double now, float target, Spring spring, bool reduced = false) {
        if (reduced) { Set(target); return; }
        if (target == target_ && spring.omega == spring_.omega && spring.zeta == spring_.zeta) return;
        const auto [x, v] = At(now);
        if (std::abs(x - target) < .0001f && std::abs(v) < .001f) { Set(target); return; }
        from_ = x;
        velocity_ = v;
        target_ = target;
        start_ = now;
        end_ = now + spring.Settle();
        spring_ = spring;
    }
private:
    Spring spring_{Feedback};
    float from_, target_, velocity_ = 0.f;
    double start_ = 0, end_ = 0;
};
}  // namespace lume::smooth
