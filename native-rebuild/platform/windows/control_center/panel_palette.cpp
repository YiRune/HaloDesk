// Copyright (c) 2026 Smooth contributors.
// Adapted from Smooth (54532c4, crates/shapes/src/color.rs and
// crates/compose/src/glass.rs), dual-licensed MIT/Apache-2.0; used under the
// MIT license (see vendor/smooth/LICENSE-MIT). Ported to C++ on 2026-12-26.
#include "platform/windows/control_center/panel_palette.h"

#include <algorithm>
#include <cmath>

namespace lume::platform::windows::control_center {
namespace {

struct Rgb {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
};

constexpr Rgb White{1.f, 1.f, 1.f};
constexpr Rgb Black{0.f, 0.f, 0.f};

Rgb FromHex(std::uint32_t hex) noexcept {
    return {
        static_cast<float>((hex >> 16u) & 0xffu) / 255.f,
        static_cast<float>((hex >> 8u) & 0xffu) / 255.f,
        static_cast<float>(hex & 0xffu) / 255.f,
    };
}

std::uint32_t QuantizeChannel(float value) noexcept {
    return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.f, 1.f) * 255.f));
}

std::uint32_t ToHex(Rgb c) noexcept {
    return (QuantizeChannel(c.r) << 16u) | (QuantizeChannel(c.g) << 8u) | QuantizeChannel(c.b);
}

Rgb Mix(Rgb a, Rgb b, float t) noexcept {
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
    };
}

float Linearize(float c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float Luminance(Rgb c) noexcept {
    return 0.2126f * Linearize(c.r) + 0.7152f * Linearize(c.g) + 0.0722f * Linearize(c.b);
}

float Contrast(Rgb a, Rgb b) noexcept {
    const float la = Luminance(a);
    const float lb = Luminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

float RemEuclid(float value, float modulus) noexcept {
    const float remainder = std::fmod(value, modulus);
    if (remainder < 0.f) {
        const float shifted = remainder + modulus;
        return shifted >= modulus ? 0.f : shifted;
    }
    return remainder == 0.f ? 0.f : remainder;
}

float Hue(Rgb c) noexcept {
    const float mx = std::max(c.r, std::max(c.g, c.b));
    const float mn = std::min(c.r, std::min(c.g, c.b));
    const float d = mx - mn;
    if (d < 1e-5f) return 0.f;
    float h = 0.f;
    if (mx == c.r) h = RemEuclid((c.g - c.b) / d, 6.f);
    else if (mx == c.g) h = (c.b - c.r) / d + 2.f;
    else h = (c.r - c.g) / d + 4.f;
    return h * 60.f;
}

Rgb FromHsl(float h, float s, float l) noexcept {
    const float c = (1.f - std::abs(2.f * l - 1.f)) * s;
    const float hp = RemEuclid(h, 360.f) / 60.f;
    const float x = c * (1.f - std::abs(std::fmod(hp, 2.f) - 1.f));
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
    switch (static_cast<unsigned>(hp)) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
    }
    const float m = l - c * 0.5f;
    return {r + m, g + m, b + m};
}

// Same colour, only lighter where it would be lost on dark glass. A grey one stays grey.
Rgb Readable(Rgb out) noexcept {
    const Rgb darkGlass = FromHex(0x131318u);
    // Blues and violets look darker than their lightness says.
    for (int i = 0; i < 8; ++i) {
        if (Contrast(out, darkGlass) >= 5.f) break;
        out = Mix(out, White, 0.08f);
    }
    return out;
}

}  // namespace

PanelPalette MakePalette(bool dark, std::uint32_t accent, float strength) {
    const float clamped = std::isnan(strength) ? 0.70f : std::clamp(strength, 0.30f, 0.95f);
    Rgb acc = FromHex(accent);
    if (dark) acc = Readable(acc);
    const float h = Hue(acc);

    PanelPalette out{};
    if (dark) {
        const Rgb base = FromHsl(h, 0.16f, 0.075f);
        const Rgb deep = FromHsl(h, 0.20f, 0.055f);
        const std::uint32_t onAccent =
            Contrast(acc, FromHex(0x101014u)) >= Contrast(acc, White) ? 0x101014u : 0xffffffu;

        out.text = 0xf6f6f8u;
        out.dim = 0xffffffu;
        out.card = 0xffffffu;
        out.track = 0xffffffu;
        out.accent = ToHex(acc);
        out.onAccent = onAccent;
        out.solid = ToHex(FromHsl(h, 0.10f, 0.09f));
        out.rim = 0xffffffu;
        out.good = 0x4ade80u;
        out.warn = 0xfbbf24u;
        out.bad = 0xf87171u;
        out.top = ToHex(base);
        out.bottom = ToHex(deep);
        out.dimAlpha = 0.66f;
        out.cardAlpha = 0.065f;
        out.trackAlpha = 0.12f;
        out.rimAlpha = 0.16f;
        out.topAlpha = clamped;
        out.bottomAlpha = std::min(clamped + 0.08f, 0.97f);
    } else {
        // White glass needs more body than black, or a dark wallpaper makes it look dirty.
        const float lightStrength = 1.f - (1.f - clamped) * 0.62f;
        const Rgb base = FromHsl(h, 0.30f, 0.97f);
        const Rgb deep = Mix(base, FromHsl(h, 0.35f, 0.90f), 0.60f);
        for (int i = 0; i < 64 && Contrast(acc, White) < 4.5f; ++i) {
            acc = Mix(acc, Black, 0.06f);
        }

        out.text = 0x16161au;
        out.dim = 0x000000u;
        out.card = 0xffffffu;
        out.track = 0x000000u;
        out.accent = ToHex(acc);
        out.onAccent = 0xffffffu;
        out.solid = ToHex(FromHsl(h, 0.16f, 0.95f));
        out.rim = 0xffffffu;
        out.good = 0x16a34au;
        out.warn = 0xb45309u;
        out.bad = 0xdc2626u;
        out.top = ToHex(base);
        out.bottom = ToHex(deep);
        out.dimAlpha = 0.62f;
        out.cardAlpha = 0.46f;
        out.trackAlpha = 0.08f;
        out.rimAlpha = 0.70f;
        out.topAlpha = lightStrength;
        out.bottomAlpha = std::min(lightStrength + 0.06f, 0.97f);
    }
    return out;
}

void PaintPanelTint(WidgetCanvas& canvas, WidgetRect rect, float radius,
                    const PanelPalette& palette, bool transparent) {
    if (!std::isfinite(rect.x) || !std::isfinite(rect.y) ||
        !std::isfinite(rect.width) || !std::isfinite(rect.height) ||
        rect.width <= 0.f || rect.height <= 0.f) {
        return;
    }
    const float maxRadius = std::min(rect.width, rect.height) * 0.5f;
    const float safeRadius = std::isfinite(radius) ? std::clamp(radius, 0.f, maxRadius) : 0.f;
    if (transparent) {
        canvas.VerticalGradient(rect, safeRadius, palette.top, palette.topAlpha,
                                palette.bottom, palette.bottomAlpha);
    } else {
        canvas.Rounded(rect, safeRadius, palette.solid, 1.f);
    }
    if (rect.width > 1.f && rect.height > 1.f && std::isfinite(palette.rimAlpha) && palette.rimAlpha > 0.f) {
        const WidgetRect rimRect{rect.x + 0.5f, rect.y + 0.5f, rect.width - 1.f, rect.height - 1.f};
        const float rimRadius = std::max(0.f, safeRadius - 0.5f);
        canvas.StrokeRounded(rimRect, rimRadius, palette.rim, palette.rimAlpha, 1.f);
    }
}

}  // namespace lume::platform::windows::control_center
