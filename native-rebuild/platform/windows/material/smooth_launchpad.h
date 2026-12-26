#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Smooth 54532c4, shapes/color.rs (dark Palette) and compose/glass.rs.
// Copyright (c) 2026 Smooth contributors. See vendor/smooth for MIT licenses.
// Launchpad and CollectionPopup both have white foregrounds, including the
// native edit. Keep the dark palette even when the system uses light controls.
namespace lume::smooth_launchpad {
inline constexpr unsigned Profile = 7;
inline constexpr float TintTop = .62f, TintBottom = .70f;
inline constexpr float RimTop = .16f, RimBottom = RimTop * .30f;
inline constexpr float Reach = 34.f;

struct Palette { std::uint32_t top, bottom, solid; };
inline Palette Dark(std::uint32_t accent) {
    const auto r = (accent >> 16) & 255u, g = (accent >> 8) & 255u, b = accent & 255u;
    const auto lo = (std::min)({r, g, b}), hi = (std::max)({r, g, b});
    // Reuse the hue by normalizing its RGB ramp. Smooth chooses hue 0 for
    // achromatic accents. All three lightness values are below 0.5.
    const auto tone = [=](float saturation, float lightness) {
        const auto channel = [=](unsigned c, bool red) {
            const float hue = hi == lo ? (red ? 1.f : 0.f) : static_cast<float>(c - lo) / (hi - lo);
            return static_cast<std::uint32_t>(std::lround(255.f * lightness * (1.f + saturation * (2.f * hue - 1.f))));
        };
        return (channel(r, true) << 16) | (channel(g, false) << 8) | channel(b, false);
    };
    return {tone(.16f, .075f), tone(.20f, .055f), tone(.10f, .09f)};
}
// Reserve both the full blur reach and the downward offset on the existing
// click-through material surface. Never grow the input or content window.
inline int Margin(float scale) {
    const float reach = std::round(Reach * scale);
    return static_cast<int>(reach + std::round(reach * .18f)) + 1;
}
enum class Layer { Clear, Tinted, Acrylic, Live, Solid };
inline Layer Select(bool transparent, bool plain, bool acrylic, bool effects, bool ready) {
    if (transparent && plain && !acrylic) return Layer::Clear;
    if (!effects) return Layer::Solid;
    if (acrylic) return Layer::Acrylic;
    if (transparent) return Layer::Tinted;
    return ready ? Layer::Live : Layer::Solid;
}
} // namespace lume::smooth_launchpad
