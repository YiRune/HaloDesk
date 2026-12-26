#pragma once
#include "platform/windows/material/smooth_launchpad.h"
#include "platform/windows/widget_ui/widget_canvas.h"

namespace lume::platform::windows {
// The acrylic wallpaper and the non-capture paths stay on the retained
// canvas. Match the live shader's top-to-bottom tint and one-DIP rim.
inline void PaintLaunchpadGlass(WidgetCanvas& target, const smooth_launchpad::Palette& palette, WidgetRect panel,
                                float radius, smooth_launchpad::Layer layer, float opacity) {
    if (layer == smooth_launchpad::Layer::Clear || layer == smooth_launchpad::Layer::Live || opacity <= 0.f) return;
    if (layer == smooth_launchpad::Layer::Solid) target.Rounded(panel, radius, palette.solid, opacity);
    const float tint = (layer == smooth_launchpad::Layer::Acrylic ? .5f : 1.f) * opacity;
    target.VerticalGradient(panel, radius, palette.top, smooth_launchpad::TintTop * tint,
                            palette.bottom, smooth_launchpad::TintBottom * tint);
    if (panel.width <= 1 || panel.height <= 1 || radius <= 0.f) return;
    const WidgetRect rim{panel.x + .5f, panel.y + .5f, panel.width - 1.f, panel.height - 1.f};
    for (int band = 0; band < 4; ++band) {
        const float y = panel.y + panel.height * band / 4.f;
        if (!target.PushClip({panel.x, y, panel.width, panel.height / 4.f})) continue;
        const float strength = smooth_launchpad::RimTop + (smooth_launchpad::RimBottom - smooth_launchpad::RimTop) * band / 3.f;
        target.StrokeRounded(rim, std::max(0.f, radius - .5f), 0xffffff, strength * opacity, 1.f);
        target.PopClip();
    }
}
} // namespace lume::platform::windows
