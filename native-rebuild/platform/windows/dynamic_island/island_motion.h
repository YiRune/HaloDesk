// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/{surface,views/mod}.rs and crates/compose/src/{glass,play}.rs.
#pragma once

#include "core/ui/smooth_motion.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>

namespace lume::platform::windows::island_motion {

// X(t) of cubic-bezier(.16, 1, .3, 1) is strictly increasing. Invert it
// before sampling Y, so the compositor and the software canvas agree.
inline float Ease(float x) {
    if (x <= 0.f || x >= 1.f) return std::clamp(x, 0.f, 1.f);
    float t = x;
    for (int i = 0; i < 5; ++i) {
        const float error = t * (.48f + t * (-.06f + .58f * t)) - x;
        t -= error / (.48f + t * (-.12f + 1.74f * t));
    }
    return 1.f - (1.f - t) * (1.f - t) * (1.f - t);
}

enum class Body { Idle, Focus, Meters, Track, Volume, Caps, Num, Notice, Detail, Music, Widgets, Reminders, History };

struct Key {
    Body body;
    std::string id{};
    std::wstring title{};
    std::uint64_t detail = 0;
    bool operator==(const Key& other) const {
        return body == other.body && id == other.id && title == other.title && detail == other.detail;
    }
};

struct Reveal {
    float outgoing = 0.f, incoming = 1.f, zoom = 1.f;
    bool Moving() const { return outgoing > 0.f || incoming < 1.f || zoom < 1.f; }
};

inline Reveal Crossfade(float seconds, bool panel) {
    // Content swaps retain the chrome. New panels grow from their pin.
    const float delay = panel ? smooth::ContentOut * .5f : 0.f;
    return {1.f - Ease(seconds / smooth::ContentOut),
            Ease((seconds - delay) / smooth::ContentIn),
            panel ? .95f + .05f * Ease(seconds / (smooth::ContentIn * 3.f)) : 1.f};
}

struct Pin {
    float left = 0.f, scale = 1.f;
    float X(float x) const { return (x - left) / scale; }
    float Y(float y) const { return y / scale; }
};

// Match the integer centre used by SetWindowPos even on odd pixel widths.
// The top is stationary. Text is laid out at the destination size just once.
inline Pin TopCentre(int livePixels, int pagePixels, float pixelsPerDip, float scale) {
    return {(static_cast<float>(livePixels / 2) - static_cast<float>(pagePixels / 2) * scale) / pixelsPerDip, scale};
}

inline float Shine(float t) {
    if (t < 0.f || t >= 1.f) return 0.f;
    if (t < .15f) return .7f + t * 2.f;
    if (t < .4f) return 1.f - (t - .15f);
    return .75f * (1.f - t) / .6f;
}

// A single immutable premultiplied sprite implements play::light's four
// gradient stops. No D2D resource creation in the per-frame glow loop.
inline const std::shared_ptr<const WidgetBitmap>& Light() {
    static const std::shared_ptr<const WidgetBitmap> light = [] {
        constexpr unsigned side = 96;
        auto image = std::make_shared<WidgetBitmap>();
        image->width = image->height = side;
        image->pixels.resize(side * side);
        for (unsigned y = 0; y < side; ++y) for (unsigned x = 0; x < side; ++x) {
            const float r = std::hypot(static_cast<float>(x) + .5f - side / 2.f,
                                       static_cast<float>(y) + .5f - side / 2.f) / (side / 2.f);
            const float value = r < .35f ? 1.f - .38f * r / .35f :
                r < .7f ? .62f - .44f * (r - .35f) / .35f : .18f * std::max(0.f, 1.f - r) / .3f;
            image->pixels[y * side + x] = static_cast<std::uint32_t>(std::lround(value * 255.f)) * 0x01010101u;
        }
        return image;
    }();
    return light;
}

} // namespace lume::platform::windows::island_motion
