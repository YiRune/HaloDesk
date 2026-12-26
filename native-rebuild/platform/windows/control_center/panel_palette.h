// Copyright (c) 2026 Smooth contributors.
// Adapted from Smooth (54532c4, crates/shapes/src/color.rs and
// crates/compose/src/glass.rs), dual-licensed MIT/Apache-2.0; used under the
// MIT license (see vendor/smooth/LICENSE-MIT). Ported to C++ on 2026-12-26.
#pragma once

#include "platform/windows/widget_ui/widget_canvas.h"
#include <cstdint>

namespace lume::platform::windows::control_center {

// 0xRRGGBB colors and paired opacities for the glass control center panel.
struct PanelPalette {
    std::uint32_t text = 0, dim = 0, card = 0, track = 0, accent = 0, onAccent = 0;
    std::uint32_t solid = 0, rim = 0, good = 0, warn = 0, bad = 0, top = 0, bottom = 0;
    float dimAlpha = 0.f, cardAlpha = 0.f, trackAlpha = 0.f, rimAlpha = 0.f;
    float topAlpha = 0.f, bottomAlpha = 0.f;
};

PanelPalette MakePalette(bool dark, std::uint32_t accent, float strength = .70f);

// Paints the panel glass tint (vertical top-to-bottom gradient when transparent,
// opaque solid fallback otherwise) and its 1-DIP inner rim stroke. External
// acrylic blur and drop shadow are owned by the caller.
void PaintPanelTint(WidgetCanvas& canvas, WidgetRect rect, float radius,
                    const PanelPalette& palette, bool transparent);

}  // namespace lume::platform::windows::control_center
